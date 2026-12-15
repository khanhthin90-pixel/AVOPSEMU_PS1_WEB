# V77: tối ưu rasterizer và inline trên MSVC

## Thay đổi
- `src/gpu_render.cpp`: bật đường SSE2 trên MSVC (`_M_X64`), nội suy u/v/màu 8 pixel một lượt, chia 32-bit ở đầu mỗi dòng.
- `src/core.cpp`: trên MSVC 16.7+, `AVOPSEMU_INLINE_LAMBDA` là `[[msvc::forceinline]]`; chuyển vị trí macro ở `bus_read8/16/32`.

## Đã kiểm tra (Linux, GCC 13, 1 nhân, renderer phần mềm, game Rascal demo)
- Hash VRAM, RAM và thanh ghi CPU trùng bản V76.
- 60.000 tam giác texture ngẫu nhiên cho VRAM giống hệt bản V76.
- Rasterizer: nhanh hơn khoảng 14% so với V76 build GCC.
- Các test GPU, CPU, hệ thống, SIO timing đã chạy đều đạt (chưa chạy đủ 62 test).

## Chưa kiểm tra
- Chưa build bằng MSVC, chưa đo trên Windows, chưa thử GTA 2, chưa nghe âm thanh thật.
- Renderer Direct3D 11 không dùng `gpu_render.cpp` để vẽ, nên không được lợi từ thay đổi này.

## Ghi nhận
- JIT (mặc định tắt) chạy chậm hơn trình thông dịch: khoảng 36 so với 61 MIPS. Chưa rõ nguyên nhân.
