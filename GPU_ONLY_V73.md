# V73 — Dựng hình 100% bằng GPU (Direct3D 11)

Trạng thái: phần lõi đã build và test trên Linux. Phần Direct3D 11 và Qt CHƯA biên dịch, CHƯA chạy (môi trường tạo bản này không có Windows, MSVC hay fxc).

Bật: Cài đặt → Đồ họa → "Dựng hình 100% bằng GPU (Direct3D 11…)". Có hiệu lực khi chạy game mới.
Không có đường lui về CPU: không có GPU feature level 11_0 (hoặc shader lỗi) thì game không khởi động và báo lỗi. Cố ý không dùng WARP vì WARP dựng bằng CPU.

## Nghiên cứu → quyết định
- Beetle PSX Vulkan (libretro): VRAM là texture trên GPU, chỉ đọc về CPU khi cần; sao chép/blit bằng compute; mask bit và semi-transparency xử lý trong pipeline. https://www.libretro.com/index.php/introducing-vulkan-psx-renderer-for-beetlemednafen-psx/
- DuckStation `gpu_hw.cpp`: gom lô, theo dõi vùng VRAM "bẩn", đọc lại VRAM chỉ khi texture/palette chồng lên vùng vừa vẽ; semi-transparency 4 chế độ, mask bit. https://git.morozoff.pro/aiden/duckstation/raw/commit/10a46a7fd84e012a6aba29f2a19585057bd75035/src/core/gpu_hw.cpp
- Hai bộ dựng trên dùng blending cố định và xấp xỉ ở vài chỗ. Dự án này đã có bộ dựng phần mềm chính xác từng điểm ảnh, nên chốt: **chạy lại đúng phép tính đó trong pixel shader** để GPU cho kết quả giống hệt, thay vì viết lại bằng blending phần cứng rồi phải đối chiếu bằng mắt.

## Thiết kế
- VRAM = texture `R32_UINT` 1024x512 trên GPU, gắn UAV. Tam giác, hình chữ nhật, đường thẳng, fill, upload (A0h), copy (80h) đều là pass shader. CPU chỉ đọc VRAM về cho GP0(C0h) và dump debug (`Gpu::sync_vram()`, lười, chỉ khi VRAM đã đổi).
- `Gpu` chỉ còn giải mã GP0 và đẩy `GpuPrim` (128 byte) sang `GpuBackend` (`src/gpu_backend.hpp`). Đường CPU giữ nguyên khi `Gpu::backend == nullptr` (capi, test, ps1_lab).
- Lõi shader `src/gpu_raster_core.hpp` viết một lần, biên dịch hai cách: HLSL (backend D3D11) và C++ (test).
- Ghi UAV trong một draw không có thứ tự, nên các primitive chỉ được gộp vào cùng draw khi vùng ghi và vùng texture/CLUT chúng đọc không giao nhau; giao nhau thì sang draw mới (D3D11 đảm bảo thứ tự giữa các draw). Đường thẳng vẽ bằng điểm, công thức dạng đóng khớp thuật toán gốc 100%.
- Hiển thị: pass "resolve" đọc vùng hiển thị 15/24-bit từ VRAM ra texture RGB, rồi presenter cũ phóng to (nearest/bilinear/scanline). Không đọc VRAM về CPU để hiển thị.
- Luồng: luồng core gọi backend, luồng UI gọi `present()`; một mutex bảo vệ context. Thứ tự khoá luôn là khoá máy → khoá backend.

## Đã kiểm chứng
`gpu_backend_equivalence_tests`: 400 ca ngẫu nhiên × 60 lệnh GP0 (tam giác/tứ giác, Gouraud, texture 4/8/15-bit, texture window, dither, 4 chế độ semi-transparency, raw, mask bit, hình chữ nhật, đường và polyline, fill, upload/copy/read có wrap) chạy cùng lúc trên bộ dựng CPU và trên đúng văn bản shader (chạy như C++): VRAM bằng nhau từng điểm ảnh, cả pass hiển thị 15/24-bit. Thử đột biến 8 chỗ trong shader, cả 8 đều bị bắt.

## Chưa kiểm chứng (cần thử trên Windows)
1. Build `avopsemu_qt` (MSVC + Qt): mã D3D11/Qt chưa từng được biên dịch.
2. Shader chưa qua `D3DCompile` thật; lỗi cú pháp HLSL nếu có sẽ hiện trong thông báo "Không biên dịch được shader …" khi chạy game.
3. Hiệu năng (số draw call, độ trễ readback). Cột "Draw call D3D11" ở tab Performance giúp đo.
4. UAV-only render qua RTV giả và đọc UAV trong pass resolve là các điểm dễ gặp khác biệt giữa driver.

## Khác biệt có chủ ý so với đường CPU
- Copy VRAM→VRAM chồng lấp: GPU chép như thể đã đọc hết vùng nguồn trước (snapshot), đường CPU chép tuần tự từng điểm. Chỉ khác khi hai vùng chồng nhau.
- Chưa có tăng độ phân giải nội bộ (giai đoạn sau, như lộ trình cũ).

## Sửa lỗi V73.1 — màn hình đen dù có âm thanh
`boot_bios`/`boot_disc` thay cả `Bus` (`bus=std::move(*fresh)`), làm `Gpu::backend` về nullptr: CPU vẽ vào VRAM cũ còn phần hiển thị đọc texture GPU trống. Backend giờ được gắn sau khi boot xong (qt/main.cpp, hàm start()).
