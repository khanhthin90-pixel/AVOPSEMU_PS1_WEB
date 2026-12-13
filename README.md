# AVOPSEMU_PS1 Web (WebAssembly, chạy trên localhost)

> **Fork đặc biệt:** Đây là một bản fork của AVOPSEMU_PS1 được port sang WebAssembly để chạy trên trình duyệt.

Lõi giả lập C++ trong `../src` được giữ nguyên (CPU, GTE, GPU phần mềm, SPU, CD-ROM, MDEC, timer, DMA). Bản web chỉ thêm:

| File | Vai trò |
|---|---|
| `src/web_api.cpp` | API C đơn luồng: `avw_boot/run/video_update/audio_pull/set_pad…` (không dùng `Runner`, mutex, WinMM, Direct3D) |
| `build_web.sh` | Biên dịch lõi + API sang `public/avopsemu.js` + `avopsemu.wasm` bằng Emscripten |
| `public/` | Trang web: `index.html`, `app.js` (nhịp chạy, video, input), `audio-worklet.js` (ống âm thanh), `style.css` |
| `serve.py` | Server tĩnh chỉ nghe `127.0.0.1` |
| `tools/native_test.cpp` | Kiểm thử API trên Linux/Windows native không cần trình duyệt |

## Chạy

```bash
# 1) Cài emsdk một lần: https://emscripten.org/docs/getting_started/downloads.html  rồi:  source emsdk_env.sh
# 2) Build lõi WASM
web/build_web.sh              # thêm SIMD=1 để bật WebAssembly SIMD + đường rasterizer SSE2 (nhanh hơn, cần trình duyệt mới)
# 3) Chạy server
python3 web/serve.py          # http://localhost:8080/
```

Trong trang: chọn **BIOS** (512 KiB, nhớ trong IndexedDB của trình duyệt) → chọn **đĩa** (một `.cue` cùng tất cả `.bin` của nó, hoặc một `.iso`) → **Khởi động**. Bỏ trống đĩa để chạy shell BIOS. File không rời máy bạn.

Phím mặc định (như bản Qt): mũi tên = D-pad, Z/X/S/A = Chéo/Tròn/Tam giác/Vuông, Q/W = L1/R1, E/R = L2/R2, Enter = Start, Shift = Select. Có preset WASD. Gamepad (mapping chuẩn) và cần trái → D-pad cũng được hỗ trợ.

## Thiết kế

* **Nhịp chạy**: mỗi `requestAnimationFrame` chạy `dt × 33 868 800` clock máy PS1 (`cd.clocks`, cùng cơ sở với `Runner` device-clock), tối đa 12 ms thực mỗi khung. Nợ clock bị chặn ở 100 ms nên sau một lần chậm không có đợt chạy bù gây dồn âm thanh (xem điều tra âm thanh V77).
* **Âm thanh**: SPU tạo 44,1 kHz; mỗi khung chuyển PCM int16 sang `AudioWorklet`. Worklet giữ ~4096 frame và chỉnh tốc độ đọc nhẹ ±2 % để bám mức đệm; hết đệm thì im lặng rồi nạp lại. **Không có time-stretch WSOLA** như bản native: khi lõi chậm hơn 1× sẽ có underrun (hiện ở bảng Thông số) thay vì kéo giãn tiếng.
* **Hình**: renderer phần mềm của lõi (`gpu.backend = null`), RGBA ra canvas, giữ tỉ lệ 4:3. Không có bản D3D11.
* **Đĩa**: ghi vào hệ file ảo (MEMFS) theo từng khối, không nhân đôi bộ nhớ. Tên file theo đúng chính tả trong `.cue` (không phân biệt hoa/thường khi ghép). Cả đĩa nằm trong RAM của tab: đĩa ~700 MB cần trần bộ nhớ 2 GB đã đặt trong `build_web.sh`.
* **Không có**: JIT x86-64 (tự tắt), đa luồng, save state, thư viện game, analog stick.

## Đã kiểm chứng / chưa kiểm chứng

Đã chạy (Linux, GCC 13): `tools/native_test.cpp` + `src/web_api.cpp` + lõi nguyên bản, SCPH1001 + Rascal Demo, 16 s giả lập: logo SONY ở 5 s (640×478) và màn Rascal ở 14 s (320×234) hiển thị đúng; 707 373 frame âm thanh kéo ra khớp số SPU tạo; đỉnh biên độ 28 399; API pad chạy được.
Đã chạy (Chromium headless): `public/*` với một lõi giả cùng API: bật/tắt nút theo trạng thái, nạp BIOS/CUE/BIN, ghép tên CUE, phím Z → bit Cross, nhịp 100 % / 60 VBlank/s, worklet giữ ~3 800 frame, 0 underrun.
**WebAssembly, Emscripten 7.0.5** (artifact trong gói này):

| Bản | Vị trí | Smoke Node | Ảnh GPU tổng hợp | Chromium headless 158 |
|---|---|---|---|---|
| Thường | `public/` | đạt | khớp bản 4.0.9 từng byte | chạy, 0 underrun |
| `SIMD=1` | `simd/` | đạt | khớp bản thường từng byte | chạy, 0 underrun |

Chỉ dùng BIOS tổng hợp. **Chưa chạy**: BIOS thật, game thật, trình duyệt có giao diện (nghe/nhìn, hiệu năng), bộ test V77 trên wasm32.

Dùng bản SIMD: chép `simd/avopsemu.js` và `simd/avopsemu.wasm` đè vào `public/` (giữ cả cặp).

Chạy lại test: `node tools/wasm_smoke.mjs public` (hoặc `simd`), `node tools/wasm_gpu.mjs public normal`. Script tạo file tạm trong thư mục hiện tại.

### Toolchain đã dùng
Emscripten frontend 7.0.5 (`8a476966`), LLVM 23.1.7 (conda-forge), Binaryen 133, Node 22. 7.0.5 mong đợi LLVM 24 và Binaryen 134, nên có cảnh báo version-check và cần `toolchain/emscripten-7.0.5-llvm23.patch` (áp vào source Emscripten, không phải V77):
`memory.copy`/`memory.fill` bằng inline asm thay builtin; bật ngoại lệ JS bằng cờ backend `-enable-emscripten-cxx-exceptions` như Emscripten 6.0.x. `build_web.sh` thêm `-sDEFAULT_TO_CXX=1`.

## Xử lý sự cố

* “Chưa có avopsemu.wasm” → chưa build, chạy `web/build_web.sh`.
* Không có tiếng → trình duyệt chặn âm thanh đến khi có thao tác: bấm Khởi động; kiểm tra “Tắt tiếng”.
* “CUE cần thêm file” → chọn đủ mọi `.bin` mà `.cue` nhắc tới.
* Đĩa `.bin` đơn lẻ không dùng được (cần `.cue` hoặc `.iso`), giống lõi native.
