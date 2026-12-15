// Hoạt cảnh nạp đĩa: OPEN -> đặt đĩa -> đóng nắp -> POWER -> TV CRT. Chỉ trình diễn, app.js vẫn điều khiển lõi.
const $ = (id) => document.getElementById(id);
const box = document.createElement('dialog');
box.id = 'insert';
box.innerHTML = `<div class="console">
  <img src="ps1.png" alt="Máy PlayStation đời đầu">
  <div class="tray"><i></i></div>
  <div class="cd"><div><span></span></div></div>
  <div class="lid"></div><div class="under"></div>
  <b class="press open"></b><b class="press power"></b><b class="led"></b>
</div><p aria-live="polite"></p><button type="button">Bỏ qua</button>`;
document.body.append(box);

// Mỗi bước: [thời lượng ms, lời dẫn, việc làm], theo đúng thứ tự trong sách hướng dẫn máy.
const add = (...c) => () => box.classList.add(...c);
const clean = (name) => name.replace(/\.(cue|iso)$/i, '');
const label = (name) => { box.querySelector('span').textContent = clean(name); };
let timers = [], current = '', ejecting = false;   // current: đĩa đang nằm trong máy
function finish() {
  if (!box.open) return;
  timers.forEach(clearTimeout); box.close();
  if (ejecting) return;
  const screen = $('screen');
  screen.classList.remove('crt-on'); void screen.offsetWidth; screen.classList.add('crt-on');
  screen.scrollIntoView({ block: 'center' });
  // Có BIOS và chưa chạy thì khởi động; đang chạy (đổi đĩa) thì giữ nguyên phiên.
  if ($('pause').disabled && !$('boot').disabled && $('biosInfo').textContent !== 'Chưa có BIOS') $('boot').click();
}
// next = '' nghĩa là chỉ lấy đĩa ra.
function play(next) {
  const old = current, powered = !$('pause').disabled;
  current = next; ejecting = !next;
  if (matchMedia('(prefers-reduced-motion: reduce)').matches) return;
  timers.forEach(clearTimeout);
  box.className = powered ? 'on' : '';
  label(old || next);
  box.querySelector('p').textContent = '';
  if (!box.open) box.showModal();
  const steps = [[300, 'Nhấn OPEN', add('push-open')]];
  if (old) steps.push(
    [1400, 'Mở nắp đĩa', add('opened', 'loaded', 'seated')],
    [1500, 'Lấy đĩa ra', () => { box.classList.remove('loaded', 'seated'); box.classList.add('out'); }]);
  else steps.push([900, 'Mở nắp đĩa', add('opened')]);
  if (next) steps.push([1600, 'Đặt đĩa, mặt nhãn hướng lên', () => { label(next); box.classList.remove('out'); box.classList.add('loaded'); }]);
  steps.push([1000, 'Đóng nắp', add('closed')]);
  if (next && !powered) steps.push([300, 'Nhấn POWER', add('push-power')], [1000, 'Đang bật máy', add('on')]);
  let t = 200;
  timers = steps.map(([ms, text, act]) => {
    const id = setTimeout(() => { act(); box.querySelector('p').textContent = text; }, t);
    t += ms; return id;
  });
  timers.push(setTimeout(finish, t));
}
box.querySelector('button').addEventListener('click', finish);
box.addEventListener('cancel', (e) => { e.preventDefault(); finish(); });
// app.js ghi "tên · N MiB" khi đĩa đã nạp xong.
new MutationObserver(() => {
  const text = $('discInfo').textContent, m = text.match(/^(.*) · \d+ MiB$/);
  if (m && document.body.dataset.page === 'play') play(m[1]);
  else if (text === 'Chưa có đĩa') current = '';
}).observe($('discInfo'), { childList: true });
// Nút "Đẩy đĩa": app.js đẩy đĩa trong lõi, ở đây chỉ diễn cảnh lấy đĩa ra.
$('eject').addEventListener('click', () => { if (current) play(''); });
// Kiểu TV, được nhớ cho lần sau.
const model = $('tvModel');
const setModel = (v) => $('tv').classList.toggle('smart', v === 'smart');
try { model.value = localStorage.getItem('avopsemu.tv') === 'smart' ? 'smart' : 'crt'; } catch {}
setModel(model.value);
model.addEventListener('change', () => {
  setModel(model.value); model.blur();   // trả phím mũi tên lại cho game
  try { localStorage.setItem('avopsemu.tv', model.value); } catch {}
});
