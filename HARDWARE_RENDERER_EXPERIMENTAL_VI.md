# Hardware renderer (thử nghiệm) — Direct3D 11

Bật: Settings → Display / Hiển thị → "Hardware renderer: Direct3D 11". Mặc định TẮT.
Lưu trong profile: [UI] HardwarePresenter=1.

Phạm vi giai đoạn 1: GPU máy chủ chỉ phóng to và hiển thị khung hình.
Việc vẽ primitive PS1 vào VRAM vẫn chạy trên CPU (gpu_render.cpp).
Áp dụng cho cả Win32 (AVOPSEMU.exe) và Qt (AVOPSEMU_Qt.exe, tab "Đồ họa").
Build Qt: cmake -S . -B build -DAVOPSEMU_QT=ON && cmake --build build --config Release --target avopsemu_qt

Dùng blt-model (DXGI_SWAP_EFFECT_DISCARD) để GDI vẫn vẽ được lên cùng cửa sổ.
Lỗi 3 lần liên tiếp thì quay về GDI và ghi log; tắt rồi bật lại để thử lại.

Build: cmake -S . -B build && cmake --build build --config Release --target pslab

## Cần kiểm tra trên Windows (chưa được build/chạy thử)
- HUD hiện "FPS D3D11" khi game đang chạy.
- Bật/tắt khi đang chạy; màn hình chào vẫn hiển thị.
- Đổi kích thước, F11, thu nhỏ rồi mở lại, kéo giãn hình.
- Phim FMV (24-bit) đúng màu.

## Giai đoạn 1.5
- Bộ lọc: Nearest, Sharp bilinear, Bilinear (chỉ D3D11). Scanline (chỉ D3D11, từ 2x).
- Integer scaling theo chiều dọc (cả GDI và D3D11), vẫn giữ 4:3.
- Cần thử trên Windows: đổi từng bộ lọc khi tạm dừng và khi chạy.

## Lộ trình giai đoạn 2 (dựng hình trên GPU, chưa làm)
1. Giao diện backend GPU, giữ renderer phần mềm làm chuẩn so sánh.
2. VRAM 1024x512 trên GPU; đồng bộ upload, copy, fill và readback.
3. Đa giác/sprite phẳng, rồi texture 4/8/15-bit và texture window.
4. Bốn chế độ semi-transparency và mask bit (phần khó nhất).
5. Sau khi khớp với bản phần mềm mới thêm tăng độ phân giải nội bộ.
