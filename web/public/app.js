// AVOPSEMU_PS1 web front end: loads the WebAssembly core, paces it on the emulated PS1 clock, presents video to a canvas,
// streams SPU audio to an AudioWorklet and maps keyboard/gamepad to the PS1 pad.
const CLOCK = 33868800;                       // PS1 CPU clock; same pacing basis as Runner(device_clock=true)
const RUN_BUDGET_MS = 28;                     // heavy scenes may use almost two 60 Hz frames instead of slowing the game
const MAX_DEBT_MS = 100;                      // never try to catch up more than this (avoids audio/video bursts after a stall)
const $ = (id) => document.getElementById(id);
const el = Object.fromEntries(['status','banner','video','idle','boot','pause','reset','full','bios','biosInfo','disc','discInfo','load','eject','swap','limit','fast','licensed','smooth','wasd','mute','vol','size','stats','keys','screen'].map((k) => [k, $(k)]));
const ctx2d = el.video.getContext('2d');

// ---------- settings ----------
const defaults = { limit: true, fast: true, licensed: true, smooth: false, wasd: false, mute: false, vol: 0.8, size: 0 };
let settings = { ...defaults };
try { settings = { ...defaults, ...JSON.parse(localStorage.getItem('avopsemu.settings') || '{}') };
  // One-time migration: older saved settings kept the licence override off.
  if (!localStorage.getItem('avopsemu.fix-disc')) { settings.licensed = true; localStorage.setItem('avopsemu.fix-disc', '1'); }
} catch {}
const saveSettings = () => { try { localStorage.setItem('avopsemu.settings', JSON.stringify(settings)); } catch {} };
for (const k of Object.keys(defaults)) {
  const input = el[k]; if (!input) continue;
  if (input.type === 'checkbox') input.checked = settings[k]; else input.value = settings[k];
  input.addEventListener('input', () => { settings[k] = input.type === 'checkbox' ? input.checked : Number(input.value); saveSettings(); applySettings(); });
}

el.size.addEventListener('change', () => el.size.blur());   // keep arrow keys for the game

// ---------- BIOS persistence (IndexedDB) ----------
const idb = () => new Promise((res, rej) => { const r = indexedDB.open('avopsemu', 1); r.onupgradeneeded = () => r.result.createObjectStore('files'); r.onsuccess = () => res(r.result); r.onerror = () => rej(r.error); });
async function idbGet(key) { try { const db = await idb(); return await new Promise((res) => { const q = db.transaction('files').objectStore('files').get(key); q.onsuccess = () => res(q.result); q.onerror = () => res(undefined); }); } catch { return undefined; } }
async function idbPut(key, value) { try { const db = await idb(); await new Promise((res) => { const t = db.transaction('files', 'readwrite'); t.objectStore('files').put(value, key); t.oncomplete = res; t.onerror = res; }); } catch {} }

// ---------- core ----------
let mod = null, api = null;
const banner = (text) => { el.banner.hidden = !text; el.banner.textContent = text || ''; };
async function loadCore() {
  try {
    const m = await import('./avopsemu.js');
    mod = await m.default();
  } catch (e) {
    banner('Chưa có avopsemu.wasm. Build bằng emsdk: web/build_web.sh, rồi tải lại trang.\n(' + e.message + ')');
    el.status.textContent = 'Chưa có lõi WASM'; return;
  }
  const w = (n, r, a) => mod.cwrap('avw_' + n, r, a);
  api = {
    boot: w('boot', 'number', ['string', 'string']), reset: w('reset', 'number', []), eject: w('eject', null, []), insert: w('insert', 'number', ['string']), run: w('run', 'number', ['number', 'number']),
    error: w('error', 'string', []), running: w('is_running', 'number', []), setFast: w('set_fast_run', null, ['number']), setLic: w('set_force_licensed', null, ['number']),
    vUpdate: w('video_update', 'number', ['number']), vData: w('video_data', 'number', []), vW: w('video_width', 'number', []), vH: w('video_height', 'number', []),
    aPull: w('audio_pull', 'number', []), aData: w('audio_data', 'number', []), pad: w('set_pad', null, ['number']),
    clocks: w('clocks', 'number', []), instr: w('instructions', 'number', []), vblanks: w('vblanks', 'number', []),
    spuGen: w('spu_generated', 'number', []), spuDrop: w('spu_dropped', 'number', []), voices: w('spu_voices', 'number', []), pc: w('pc', 'number', []),
  };
  el.status.textContent = 'Lõi WASM sẵn sàng';
  applySettings(); updateButtons();
}
function applySettings() {
  el.video.classList.toggle('smooth', settings.smooth);
  if (settings.size) el.screen.parentElement.style.setProperty('--screen-w', settings.size + 'px'); else el.screen.parentElement.style.removeProperty('--screen-w');
  if (api) { api.setFast(settings.fast ? 1 : 0); api.setLic(settings.licensed ? 1 : 0); }
  if (gain) gain.gain.value = settings.mute ? 0 : settings.vol;
  renderKeys();
}

// ---------- files ----------
let biosBytes = null, discPath = '', discLabel = '', discRegion = '', discLoading = false;
async function setBios(bytes, label) {
  if (bytes.length !== 512 * 1024) { banner(`BIOS phải đúng 512 KiB (file này ${(bytes.length / 1024).toFixed(0)} KiB)`); return; }
  biosBytes = bytes; banner(''); el.biosInfo.textContent = label + ' · 512 KiB'; updateButtons();
}
el.bios.addEventListener('change', async () => {
  const f = el.bios.files[0]; if (!f) return;
  const bytes = new Uint8Array(await f.arrayBuffer());
  await setBios(bytes, f.name); if (biosBytes) await idbPut('bios', { name: f.name, bytes });
});
async function rmTree(path) {
  const FS = mod.FS; let entries = []; try { entries = FS.readdir(path).filter((n) => n !== '.' && n !== '..'); } catch { return; }
  for (const n of entries) { const p = path + '/' + n; const st = FS.stat(p); if (FS.isDir(st.mode)) { await rmTree(p); FS.rmdir(p); } else FS.unlink(p); }
}
async function writeChunked(path, file, onProgress) {
  const FS = mod.FS, stream = FS.open(path, 'w'), reader = file.stream().getReader(); let done = 0;
  try { for (;;) { const { done: end, value } = await reader.read(); if (end) break; FS.write(stream, value, 0, value.length); done += value.length; onProgress(done / Math.max(1, file.size)); } }
  finally { FS.close(stream); }
}
el.disc.addEventListener('change', async () => {
  if (!mod) { banner('Lõi WASM chưa sẵn sàng'); return; }
  const files = [...el.disc.files]; if (!files.length) return;
  const cue = files.find((f) => /\.cue$/i.test(f.name)), iso = files.find((f) => /\.iso$/i.test(f.name));
  if (!cue && !iso) { banner('Cần một file .cue (kèm các .bin của nó) hoặc một file .iso'); return; }
  banner(''); discPath = ''; discLabel = ''; discRegion = ''; discLoading = true; updateButtons();
  // Running machine: open the tray first and keep it open briefly so the game can see the change. No reset.
  const swapping = running, openedAt = performance.now();
  if (swapping) api.eject();
  try {
    const FS = mod.FS; try { FS.mkdir('/disc'); } catch {} await rmTree('/disc');
    const total = files.reduce((s, f) => s + f.size, 0); let before = 0;
    el.load.hidden = false;
    let refs = [];
    if (cue) { const text = await cue.text(); refs = [...text.matchAll(/FILE\s+(?:"([^"]+)"|(\S+))/gi)].map((m) => m[1] || m[2]); }
    for (const f of files) {
      // CUE names are matched case-insensitively and written under the exact spelling the CUE uses.
      const ref = refs.find((r) => r.toLowerCase() === f.name.toLowerCase());
      const target = '/disc/' + (ref || f.name).replace(/[\\/]/g, '_');
      await writeChunked(target, f, (p) => { el.load.value = (before + p * f.size) / total; });
      before += f.size;
    }
    const missing = refs.filter((r) => !files.some((f) => f.name.toLowerCase() === r.toLowerCase()));
    if (missing.length) throw new Error('CUE cần thêm file: ' + missing.join(', '));
    const main = cue || iso; discPath = '/disc/' + main.name.replace(/[\\/]/g, '_'); discLabel = main.name;
    discRegion = await readDiscRegion(files);
    if (swapping) {
      await new Promise((done) => setTimeout(done, Math.max(0, 1500 - (performance.now() - openedAt))));
      if (api.insert(discPath)) throw new Error(api.error());
    }
    el.discInfo.textContent = `${main.name} · ${(total / 1048576).toFixed(0)} MiB`;
  } catch (e) { banner('Nạp đĩa lỗi: ' + e.message); discPath = ''; el.discInfo.textContent = 'Chưa có đĩa'; }
  el.load.hidden = true; discLoading = false; updateButtons();
});

// ---------- region check ----------
// Retail discs carry "Licensed by Sony Computer Entertainment America/Europe/Inc." in sector 4.
async function readDiscRegion(files) {
  for (const f of files.filter((x) => /\.(bin|iso|img)$/i.test(x.name))) {
    const text = new TextDecoder('latin1').decode(await f.slice(0, 16 * 2352).arrayBuffer());
    const at = text.search(/Licensed\s+by/);
    if (at < 0) continue;
    const line = text.slice(at, at + 120);
    return /Amer/.test(line) ? 'A' : /Euro/.test(line) ? 'E' : /Inc/.test(line) ? 'I' : '';
  }
  return '';
}
function biosRegion() {
  const m = new TextDecoder('latin1').decode(biosBytes).match(/System ROM Version[ -~]*?([AEI])(?![ -~])/);
  return m ? m[1] : '';
}
const REGION = { A: 'Mỹ (NTSC-U)', E: 'Châu Âu (PAL)', I: 'Nhật (NTSC-J)' };

// ---------- audio ----------
let audioCtx = null, node = null, gain = null, audioStats = { buffered: 0, underruns: 0, dropped: 0, adjust: 0 };
async function ensureAudio() {
  if (audioCtx) { if (audioCtx.state === 'suspended') await audioCtx.resume(); node.port.postMessage({ reset: true }); return true; }
  try {
    try { audioCtx = new AudioContext({ sampleRate: 44100, latencyHint: 'interactive' }); } catch { audioCtx = new AudioContext({ latencyHint: 'interactive' }); }
    await audioCtx.audioWorklet.addModule('audio-worklet.js');
    node = new AudioWorkletNode(audioCtx, 'psx-sink', { numberOfInputs: 0, outputChannelCount: [2] });
    gain = audioCtx.createGain(); gain.gain.value = settings.mute ? 0 : settings.vol;
    node.connect(gain).connect(audioCtx.destination);
    node.port.onmessage = (e) => { audioStats = e.data; };
    await audioCtx.resume(); return true;
  } catch (e) { banner('Không mở được âm thanh: ' + e.message + '\nEmulator vẫn chạy không tiếng.'); audioCtx = null; node = null; return false; }
}
function pumpAudio() {
  const n = api.aPull(); if (!n || !node) return;
  const pcm = new Int16Array(mod.HEAPU8.buffer, api.aData(), n * 2).slice();   // copy out of wasm memory before transfer
  node.port.postMessage({ pcm }, [pcm.buffer]);
}

// ---------- input ----------
const KEYMAPS = {
  default: { ShiftLeft: 0, ShiftRight: 0, Enter: 3, ArrowUp: 4, ArrowRight: 5, ArrowDown: 6, ArrowLeft: 7, KeyE: 8, KeyR: 9, KeyQ: 10, KeyW: 11, KeyS: 12, KeyX: 13, KeyZ: 14, KeyA: 15 },
  wasd: { Tab: 0, Enter: 3, KeyW: 4, KeyD: 5, KeyS: 6, KeyA: 7, Digit1: 8, Digit3: 9, KeyQ: 10, KeyE: 11, KeyI: 12, KeyK: 13, KeyJ: 14, KeyU: 15 },
};
const NAMES = ['Select', 'L3', 'R3', 'Start', 'Lên', 'Phải', 'Xuống', 'Trái', 'L2', 'R2', 'L1', 'R1', 'Tam giác', 'Tròn', 'Chéo', 'Vuông'];
const PAD_MAP = [14, 13, 15, 12, 10, 11, 8, 9, 0, 3, 1, 2, 4, 6, 7, 5];   // standard gamepad button index -> PS1 bit
const held = new Set();
const activeMap = () => (settings.wasd ? KEYMAPS.wasd : KEYMAPS.default);
function renderKeys() {
  const m = activeMap(); const rows = {};
  for (const [code, bit] of Object.entries(m)) (rows[bit] ||= []).push(code.replace('Key', '').replace('Digit', '').replace('Arrow', '↔'.slice(0, 0)));
  el.keys.textContent = Object.keys(rows).map((b) => `${NAMES[b]}: ${rows[b].join('/')}`).join(' · ') + ' · Gamepad: dùng mapping chuẩn';
}
addEventListener('keydown', (e) => { if (e.target.closest?.('input,select,textarea') && e.target.type !== 'checkbox') return; if (e.code in activeMap()) { held.add(e.code); e.preventDefault(); } });
addEventListener('keyup', (e) => { if (e.code in activeMap()) { held.delete(e.code); e.preventDefault(); } });
addEventListener('blur', () => held.clear());
function padMask() {
  let mask = 0xffff; const m = activeMap();
  for (const code of held) mask &= ~(1 << m[code]);
  for (const gp of navigator.getGamepads?.() || []) {
    if (!gp || !gp.connected) continue;
    gp.buttons.forEach((b, i) => { if (b.pressed && PAD_MAP[i] !== undefined && i < 16) mask &= ~(1 << PAD_MAP[i]); });
    const [x = 0, y = 0] = gp.axes; if (x < -0.5) mask &= ~(1 << 7); if (x > 0.5) mask &= ~(1 << 5); if (y < -0.5) mask &= ~(1 << 4); if (y > 0.5) mask &= ~(1 << 6);
  }
  return mask;
}

// ---------- main loop ----------
let running = false, paused = false, last = 0, debt = 0, raf = 0;
const meter = { t: 0, clocks: 0, vblanks: 0, frames: 0, speed: 0, videoHz: 0, fps: 0, runMs: 0, maxMs: 0 };
function loop(now) {
  raf = requestAnimationFrame(loop);
  if (!running || paused) { last = now; return; }
  const dt = Math.min(now - last, MAX_DEBT_MS); last = now;
  api.pad(padMask());
  let executed;
  if (settings.limit) {
    const want = debt + dt * CLOCK / 1000;
    const t0 = performance.now(); executed = api.run(want, RUN_BUDGET_MS); const ms = performance.now() - t0; meter.runMs += ms; meter.maxMs = Math.max(meter.maxMs, ms);
    debt = Math.min(Math.max(want - executed, 0), CLOCK * MAX_DEBT_MS / 1000);
  } else { debt = 0; const t0 = performance.now(); executed = api.run(1e12, 12); meter.runMs += performance.now() - t0; }
  meter.clocks += executed; meter.frames++;
  pumpAudio();
  if (api.vUpdate(0)) {
    const w = api.vW(), h = api.vH();
    if (el.video.width !== w || el.video.height !== h) { el.video.width = w; el.video.height = h; }
    ctx2d.putImageData(new ImageData(new Uint8ClampedArray(mod.HEAPU8.buffer, api.vData(), w * h * 4), w, h), 0, 0);
  }
  if (!api.running()) { running = false; banner('Emulator dừng: ' + api.error()); el.status.textContent = 'Đã dừng do lỗi'; updateButtons(); }
  if (now - meter.t >= 500) refreshStats(now);
}
function refreshStats(now) {
  const sec = (now - meter.t) / 1000; if (meter.t) {
    meter.speed = meter.clocks / (sec * CLOCK) * 100;
    const vb = api.vblanks(); meter.videoHz = (vb - meter.vblanks) / sec; meter.vblanks = vb;
    meter.fps = meter.frames / sec; meter.cpuLoad = meter.runMs / (sec * 1000) * 100;
  } else meter.vblanks = api.vblanks();
  meter.t = now; meter.clocks = 0; meter.frames = 0; meter.runMs = 0;
  const worst = meter.maxMs; meter.maxMs = 0;
  const rows = [
    ['Tốc độ so với PS1', meter.speed.toFixed(0) + ' %', running && settings.limit && meter.speed < 90],
    ['Thời gian giả lập', (api.clocks() / CLOCK).toFixed(1) + ' s'],
    ['VBlank/s (mô hình)', meter.videoHz.toFixed(1)],
    ['Khung trình duyệt/s', meter.fps.toFixed(0)],
    ['Tải lõi (ms chạy / ms thực)', (meter.cpuLoad || 0).toFixed(0) + ' %'],
    ['Khung nặng nhất (ms lõi)', worst.toFixed(1), worst > 16.7],
    ['Âm thanh: buffer (frame)', String(audioStats.buffered), false],
    ['Underrun', String(audioStats.underruns), audioStats.underruns > 0],
    ['Drop (host)', String(audioStats.dropped), audioStats.dropped > 0],
    ['Chỉnh tempo thiết bị', (audioStats.adjust * 100).toFixed(2) + ' %'],
    ['SPU frame tạo / drop lõi', `${api.spuGen().toFixed(0)} / ${api.spuDrop().toFixed(0)}`],
    ['Voice đang phát', String(api.voices())],
    ['PC', '0x' + (api.pc() >>> 0).toString(16).padStart(8, '0')],
  ];
  el.stats.innerHTML = rows.map(([k, v, warn]) => `<tr class="${warn ? 'warn' : ''}"><td>${k}</td><td>${v}</td></tr>`).join('');
}

// ---------- controls ----------
function updateButtons() {
  el.boot.disabled = !api || !biosBytes || discLoading; el.pause.disabled = !running; el.eject.disabled = !running || discLoading; el.swap.disabled = !api || discLoading; el.reset.disabled = discLoading || !api || !biosBytes;
  el.pause.textContent = paused ? 'Tiếp tục' : 'Tạm dừng'; el.idle.hidden = running;
  el.status.textContent = !api ? el.status.textContent : running ? (paused ? 'Đã tạm dừng' : 'Đang chạy' + (discLabel ? ' · ' + discLabel : ' · BIOS')) : (el.status.textContent === 'Đã dừng do lỗi' ? 'Đã dừng do lỗi' : 'Sẵn sàng');
}
async function start() {
  banner(''); await ensureAudio();
  mod.FS.writeFile('/bios.bin', biosBytes);
  applySettings();
  if (api.boot('/bios.bin', discPath)) { banner('Khởi động lỗi: ' + api.error()); return; }
  running = true; paused = false; debt = 0; last = performance.now(); meter.t = 0; meter.vblanks = 0;
  api.vUpdate(1); updateButtons();
  const b = biosRegion();
  if (discPath && discRegion && b && b !== discRegion) banner(`Đĩa vùng ${REGION[discRegion]} nhưng BIOS vùng ${REGION[b]}. Nếu vẫn hiện menu PS1, hãy chọn BIOS cùng vùng với đĩa.`);
  else if (!discPath) banner('Chưa nạp đĩa nên chỉ vào menu BIOS. Chọn file .cue cùng các .bin rồi bấm Khởi động.');
}
el.boot.addEventListener('click', start);
el.eject.addEventListener('click', () => { api.eject(); discPath = ''; discLabel = ''; discRegion = ''; el.disc.value = ''; el.discInfo.textContent = 'Khay đĩa đang mở'; updateButtons(); });
el.swap.addEventListener('click', () => { el.disc.value = ''; el.disc.click(); });
el.reset.addEventListener('click', start);
el.pause.addEventListener('click', async () => { paused = !paused; if (audioCtx) paused ? await audioCtx.suspend() : await audioCtx.resume(); last = performance.now(); updateButtons(); });
el.full.addEventListener('click', () => { document.fullscreenElement ? document.exitFullscreen() : el.screen.requestFullscreen?.(); });

// ---------- boot ----------
(async () => {
  renderKeys(); updateButtons();
  const saved = await idbGet('bios'); if (saved?.bytes) await setBios(saved.bytes, saved.name + ' (đã nhớ)');
  await loadCore(); raf = requestAnimationFrame(loop);
})();
