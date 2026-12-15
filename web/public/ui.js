// Presentation only: page routing, local game list, touch pad. The emulator is driven by app.js.
const $ = (id) => document.getElementById(id);
const PAGES = ['home', 'play', 'library', 'downloads', 'about'];
function route() {
  const page = PAGES.includes(location.hash.slice(1)) ? location.hash.slice(1) : 'home';
  releaseAll();
  document.body.dataset.page = page;
  for (const a of document.querySelectorAll('nav a')) a.toggleAttribute('aria-current', a.hash === '#' + page);
  scrollTo(0, 0);
}
// Outside Play, keep game key mappings (Enter, arrows...) from swallowing normal page keys.
for (const type of ['keydown', 'keyup']) addEventListener(type, (e) => { if (document.body.dataset.page !== 'play') e.stopPropagation(); }, true);

// Touch buttons send the same key codes that app.js already maps, so no new input path into the core.
const CODES = {   // PS1 pad bit -> [default map, WASD map]
  0: ['ShiftLeft', 'Tab'], 3: ['Enter', 'Enter'], 4: ['ArrowUp', 'KeyW'], 5: ['ArrowRight', 'KeyD'], 6: ['ArrowDown', 'KeyS'], 7: ['ArrowLeft', 'KeyA'],
  8: ['KeyE', 'Digit1'], 9: ['KeyR', 'Digit3'], 10: ['KeyQ', 'KeyQ'], 11: ['KeyW', 'KeyE'], 12: ['KeyS', 'KeyI'], 13: ['KeyX', 'KeyK'], 14: ['KeyZ', 'KeyJ'], 15: ['KeyA', 'KeyU'],
};
const down = new Map();   // button -> key code sent
const send = (type, code) => dispatchEvent(new KeyboardEvent(type, { code, cancelable: true }));
function release(btn) { const code = down.get(btn); if (!code) return; down.delete(btn); btn.classList.remove('on'); send('keyup', code); }
function releaseAll() { for (const b of [...down.keys()]) release(b); }
for (const btn of document.querySelectorAll('#touch button')) {
  btn.addEventListener('pointerdown', (e) => { e.preventDefault(); release(btn); const code = CODES[btn.dataset.bit][$('wasd').checked ? 1 : 0]; down.set(btn, code); btn.classList.add('on'); send('keydown', code); });
  for (const t of ['pointerup', 'pointercancel', 'lostpointercapture', 'pointerleave']) btn.addEventListener(t, () => release(btn));
  btn.addEventListener('contextmenu', (e) => e.preventDefault());
}
addEventListener('blur', releaseAll);
function showPad(on) { releaseAll(); $('touch').hidden = !on; $('padToggle').setAttribute('aria-pressed', on); }
$('padToggle').addEventListener('click', () => showPad($('touch').hidden));
showPad(matchMedia('(pointer: coarse)').matches);

// Library: metadata only, recorded after app.js reports a disc as loaded.
const KEY = 'avopsemu.library';
let games = [];
try { const saved = JSON.parse(localStorage.getItem(KEY) || '[]'); if (Array.isArray(saved)) games = saved; } catch {}
const save = () => { try { localStorage.setItem(KEY, JSON.stringify(games)); } catch {} };
const node = (tag, text) => Object.assign(document.createElement(tag), { textContent: text });
function render() {
  const list = $('games'); list.replaceChildren();
  if (!games.length) { const li = node('li', 'Chưa có game nào. Nạp đĩa ở mục Play để thêm vào đây.'); list.append(li); return; }
  for (const g of games) {
    const li = node('li', ''), info = node('div', g.name), pick = node('button', 'Chọn lại file'), del = node('button', 'Xóa');
    info.append(node('small', `${g.mib} MiB, ${g.files} file, nạp ngày ${g.date}`));
    pick.addEventListener('click', () => { location.hash = 'play'; $('disc').click(); });
    del.addEventListener('click', () => { games = games.filter((x) => x !== g); save(); render(); });
    li.append(info, pick, del); list.append(li);
  }
}
new MutationObserver(() => {
  const m = $('discInfo').textContent.match(/^(.*) · (\d+) MiB$/); if (!m) return;
  games = [{ name: m[1], mib: m[2], files: $('disc').files.length, date: new Date().toLocaleDateString('vi-VN') }, ...games.filter((g) => g.name !== m[1])];
  save(); render();
}).observe($('discInfo'), { childList: true });
render();
addEventListener('hashchange', route);
route();
