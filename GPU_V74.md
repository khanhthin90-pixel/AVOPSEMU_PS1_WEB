# V74 — Rà soát bộ xử lý lệnh GPU, sửa lỗi gom lô D3D11, thêm gom lô bằng ROV (có đường lui)

Xuất phát từ V73. Không đổi kiến trúc, không đổi timing SIO / CD-ROM / DMA / GPU / interrupt. Không đụng CPU, SPU, CD-ROM.

## 1. Mức độ xác minh (phân biệt rõ 5 mức)

| Mức | Trạng thái |
|---|---|
| 1. Đã viết code | Có (mục 3). |
| 2. Build thành công | Linux, GCC 13.3, Release, CMake + Ninja: toàn bộ 176 target, 0 cảnh báo. `src/d3d11_gpu_backend.cpp` mới chỉ qua `-fsyntax-only -Wall -Wextra` với header Windows của mingw-w64 (0 lỗi, 0 cảnh báo; có đối chứng âm tính). **Chưa** build bằng MSVC, **chưa** link, **chưa** build Qt. |
| 3. Unit test | `ctest`: 61/61 đạt (59 test cũ + 2 test mới). Một assertion cũ trong `gpu_tests.cpp` đã đổi, xem mục 4. |
| 4. Emulator chạy BIOS/game | **Chưa làm.** Môi trường tạo bản này không có Windows, không có GPU, không có BIOS/game. |
| 5. Xác minh hình ảnh, âm thanh, timing thực tế | **Chưa làm.** Không có số liệu hiệu năng D3D11 nào. |

## 2. Phát hiện

### F1 — Bộ giải mã GP0/GP1 ném exception với lệnh mà phần cứng coi là NOP/mirror
- Bằng chứng: `src/gpu.cpp` (V73) chỉ chấp nhận 00h, 01h, 02h, 1Fh, E1h–E6h, 20h–7Fh, 80h, A0h, C0h; mọi opcode khác `throw std::runtime_error("Unsupported GP0 word ...")`. GP1 ngoài 00h–09h và 10h–1Fh cũng `throw`.
- PSX-SPX: `GP0(04h..1Eh, E0h, E7h..EFh)` là mirror của NOP; với lệnh VRAM-transfer chỉ 3 bit cao chọn lệnh (80h–9Fh copy, A0h–BFh upload, C0h–DFh read), 29 bit còn lại bị bỏ qua; `GP1(0Ah, 0Ch..0Fh, 21h..3Fh)` là "N/A", `GP1(40h..FFh)` là mirror.
- Sửa: các lệnh trên được nhận và bỏ qua (đếm vào `Gpu::ignored_commands`), không còn ném exception. Opcode mirror 81h–9Fh/A1h–BFh/C1h–DFh được chuẩn hóa về 80h/A0h/C0h.
- Mức chắc chắn: **PROVEN** ở mức đọc code + test mới (`gpu_command_tests`). **UNKNOWN**: có game thật nào gửi các lệnh này hay không (chưa kiểm).
- Lưu ý có chủ ý: PSX-SPX nói `GP0(03h)` "không phải NOP" (chiếm chỗ trong FIFO, chưa rõ chức năng); ở đây nó bị bỏ qua. `GP0(F0h..FFh)` PSX-SPX không liệt kê rõ; được xử lý như NOP.
- Rủi ro regression: thấp. Hành vi duy nhất đổi: từ "dừng emulator" sang "bỏ qua".

### F2 — Gom lô D3D11 thiếu kiểm tra ghi-sau-đọc (WAR)
- Bằng chứng: `D3D11GpuBackend::conflicts()` (V73) chỉ so vùng ghi mới với vùng ghi cũ (WAW) và vùng đọc mới (texture page, CLUT) với vùng ghi cũ (RAW). Nó không so vùng ghi mới với vùng đọc của các primitive cũ trong cùng draw call. Trong một draw call, thứ tự pixel shader trên UAV không được bảo đảm, nên primitive cũ có thể đọc texel đã bị primitive mới ghi.
- Kiểm chứng bằng mô hình: `tests/gpu_batch_plan_tests.cpp` chạy lõi shader thật (`gpu_raster_core.hpp` như C++) trên các chuỗi primitive ngẫu nhiên, một lần tuần tự và một lần theo nhóm của planner với lịch pixel đối kháng. Quy tắc V73 cho kết quả VRAM sai ở 153–171 trên 300 chuỗi (mỗi seed), quy tắc mới 0 sai trên 126.000 primitive.
- Sửa: logic tách ra `src/gpu_batch_plan.hpp` (thuần C++), theo dõi cả vùng đọc, thêm kiểm tra WAR.
- Mức chắc chắn: lỗi trong mô hình **PROVEN**. Việc nó có xảy ra trên GPU thật hay trong game nào: **UNKNOWN** (phụ thuộc driver và hiếm: primitive vẽ vào vùng mà primitive trước đó trong cùng lô lấy texture).
- Rủi ro regression: sẽ tách lô nhiều hơn ở các trường hợp đó, đổi lại đúng thứ tự.

### F3 — Gom lô bằng Rasterizer Ordered Views (tùy chọn, có đường lui)
- Cơ sở: ROV bảo đảm các lần gọi pixel shader chồng nhau trên **cùng tọa độ pixel** trong cùng draw call được thực thi theo thứ tự hình học được gửi (Microsoft Learn, DirectX-Specs). DuckStation và PCSX2 dùng ROV cho blending chính xác.
- Áp dụng: khi có ROV, ghi-ghi chồng nhau (WAW) không cần tách draw call; đọc-sau-ghi và ghi-sau-đọc vẫn tách, vì ROV chỉ sắp thứ tự truy cập vào đúng tọa độ của invocation, còn texture/CLUT đọc ở tọa độ khác.
- Chỉ `ps_quad` (tam giác, hình chữ nhật, fill, copy, upload) có biến thể ROV. `ps_line`, `ps_resolve`, vertex shader giữ UAV thường (đường luôn là draw call riêng).
- Đường lui, tự động: thiết bị không báo `ROVsSupported` → V73 (UAV thường). Có ROV nhưng shader không biên dịch/tạo được → rơi về UAV thường và lưu lý do vào `rov_fallback_reason()`. Tắt thủ công: đặt biến môi trường `AVOPSEMU_D3D11_NO_ROV=1`, hoặc `initialize(error, false)`. Thiết bị được tạo với feature level 11_1 trước, rồi 11_0 (runtime không biết 11_1 trả E_INVALIDARG thì thử lại 11_0).
- Kiểm chứng:
  - Planner (cả hai chế độ) đúng dưới lịch thực thi đối kháng: **PROVEN trong mô hình**. Chế độ ROV giảm số draw call 28% trên tải tổng hợp (2316 → 1657 cho 160 chuỗi); đây là số tổng hợp, không đại diện game thật.
  - HLSL biến thể ROV biên dịch được bằng DXC SM 6.0 (cả 6 entry point), bản asm sinh ra có cờ "Raster Ordered UAVs": **PROVEN cho DXC**. `fxc ps_5_0` (cái `D3DCompile` thực dùng): **UNKNOWN**.
  - Hành vi driver thật, hiệu năng thật, mọi thứ trên Windows: **UNKNOWN**.
- Giới hạn đã biết (không sửa): primitive tự lấy texture từ chính vùng nó đang vẽ phụ thuộc thứ tự pixel trong primitive; CPU rasterizer đi theo hàng, GPU không có thứ tự. Gom lô không giải quyết được. Trường hợp copy VRAM→VRAM chồng lấp đã có snapshot riêng từ V73.
- Rủi ro regression: ROV có thể chậm hơn trên một số GPU/driver. Cần đo A/B bằng `AVOPSEMU_D3D11_NO_ROV=1` trước khi giữ làm mặc định (đúng nguyên tắc "không giữ tối ưu nếu không có benchmark A/B").

## 3. File đổi / thêm
- `src/gpu.cpp`, `src/gpu.hpp`: F1 (thêm `ignored_commands`).
- `src/gpu_batch_plan.hpp` (mới): planner RAW/WAR/WAW, chế độ ROV.
- `src/d3d11_gpu_backend.cpp`, `src/d3d11_gpu_backend.hpp`: dùng planner, phát hiện ROV, hai biến thể shader, đường lui.
- `tests/gpu_command_tests.cpp` (mới), `tests/gpu_batch_plan_tests.cpp` (mới), `CMakeLists.txt` (đăng ký 2 test).
- `tests/gpu_tests.cpp`: đổi 1 assertion (mục 4).

## 4. Thay đổi test cũ (cần bạn xác nhận)
`tests/gpu_tests.cpp` từng khẳng định `GP0(90h)` phải bị từ chối. Theo PSX-SPX đó là mirror hợp lệ của VRAM→VRAM copy. Assertion đã đổi thành: `GP0(90h)` mở một packet copy (`count==1`) và `GP1(01h)` hủy nó. Nếu bạn muốn giữ chính sách chặt cũ cho 81h–9Fh/A1h–BFh/C1h–DFh, chỉ cần bỏ dòng chuẩn hóa trong `gpu.cpp` và hoàn nguyên assertion.

## 5. Benchmark
`ps1_gpu_benchmark` (rasterizer CPU, không đi qua phần đã sửa) trước/sau: hash framebuffer giống hệt (`0xea344a86f5bedf32`), median textured Gouraud 65,5 ms → 66,6 ms, nằm trong biên độ giữa các lần chạy (64,3–67,5 so với 64,9–69,8). Không kết luận được khác biệt. Không có benchmark nào đo đường D3D11.

## 6. Đề xuất kiểm tra tiếp (trên Windows)
1. Build MSVC + Qt (V73 cũng chưa từng được build ở đó).
2. Khởi chạy một game ở chế độ GPU, đọc `rov_enabled()` và `rov_fallback_reason()`; xem có thông báo "Không biên dịch được shader ps_quad" không.
3. So sánh hash framebuffer và số draw call (tab Performance) giữa `AVOPSEMU_D3D11_NO_ROV=1` và mặc định, trên cùng cảnh GTA 2.
4. Chỉ giữ ROV mặc định nếu có lợi thật trên GPU của bạn.

## Nguồn tham khảo
- PSX-SPX, Graphics Processing Unit (GPU): https://forge.chapril.org/ABelliqueux/psx-spx.github.io/src/branch/master/docs/graphicsprocessingunitgpu.md
- Microsoft Learn, Rasterizer Order Views (D3D11): https://learn.microsoft.com/en-ie/Windows/Win32/direct3d11/rasterizer-order-views
- Microsoft DirectX-Specs, Rasterizer Ordered Views: https://microsoft.github.io/DirectX-Specs/d3d/RasterOrderViews.html
- D3D11_FEATURE_DATA_D3D11_OPTIONS2 (`ROVsSupported`): https://learn.microsoft.com/en-us/windows/win32/api/d3d11/ns-d3d11-d3d11_feature_data_d3d11_options2
- DuckStation README (ROV/Fragment Shader Interlock): https://raw.githubusercontent.com/stenzek/duckstation/master/README.md
- PCSX2 2.8 (ROV trên D3D11/D3D12/Vulkan): https://pcsx2.net/blog/2026/pcsx2-2.8/
- psxdev.net, thread về GP0 NOP/GP1(10h) mirrors: https://www.psxdev.net/forum/viewtopic.php?p=14134
