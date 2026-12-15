# V78: rasterizer SSE2 cho tam giác không texture, texture bán trong suốt và texture raw

## Thay đổi (chỉ `src/gpu_render.cpp`)
- Tam giác không texture (flat/Gouraud, có hoặc không dither, semi-transparent, check/force mask): chuyển sang số học
  int32 (`Lane`) và SSE2 8 pixel một lượt, cùng cách đường texture đã dùng. Trước đây đường này còn dùng `DivStep` int64
  và gọi `Gpu::pixel()` từng điểm ảnh.
- Hàm `blend8()` trộn semi-transparency cho 8 pixel (4 chế độ), cùng số học với `switch` vô hướng.
- Đường texture: nhánh SSE2 giờ cũng chạy cho `semi` và `raw` (trước đây chỉ opaque không raw). Chỉ các texel có bit 15 mới
  được trộn; điều kiện `vector_ok` (không chồng lấn trang texture/CLUT) giữ nguyên.
- Build `-DAVOPSEMU_TEXTURED_TRIANGLE_REFERENCE` vẫn dùng đường tham chiếu cũ. Không có SSE2 thì đường vô hướng chạy.

## Đo (Linux, GCC 13.3, 1 nhân, Release -O3 + LTO, trung vị)
| Kịch bản | Trước | Sau |
|---|---|---|
| `ps1_gpu_benchmark` Gouraud không texture | 34,5 ms | 7,5 ms (x4,6) |
| `ps1_gpu_benchmark` texture semi-transparent | 70,1 ms | 24,6 ms (x2,85) |
| flat semi / flat dither (tam giác 320x240, 60 lần) | 9-10 / 4,1 ms | 0,8-1,0 / 0,3 ms |
| Gouraud semi (4 chế độ) | 14-16 ms | 2,9-3,3 ms |
| texture 4/8-bit CLUT semi | 43-44 ms | 9 ms |
| texture 15-bit raw | 16 ms | 3,5 ms |
| Rasterizer khi boot BIOS + Catch Stars (150M lệnh) | 201 ms | 110 ms |

Các đường opaque/modulated không đổi (nằm trong nhiễu ±2%). Tốc độ CPU không đổi: `run_fast` có mã máy và địa chỉ giống
hệt bản V77. Với workload phụ thuộc CPU (BIOS, demo nhỏ) số MIPS không đổi; lợi ích nằm ở cảnh nhiều đa giác.

## Đã kiểm tra
- `ctest`: 63/63 đạt, gồm `gpu_raster_equivalence_tests`, `gpu_backend_equivalence_tests`, `gpu_tests`, `polygon_tests`,
  `line_tests`, `performance_equivalence_tests`, `cpu_run_equivalence_tests`.
- 33 kịch bản benchmark mở rộng: hash VRAM đầy đủ giống hệt bản V77 (cả 4 chế độ blend, raw, dither, mask, CLUT 4/8/15-bit).
- Fuzz so với bản V77: 6 seed x 150.000 primitive ngẫu nhiên (mọi tổ hợp cờ, cửa sổ cắt, texture chồng lên vùng vẽ) và
  3 seed x 6.000 đều trùng hash.
- Build không SSE2 (đường vô hướng): benchmark và fuzz trùng hash với V77.
- Chạy giả lập thật (BIOS 4.5 + Catch Stars 150M lệnh, `dma_polygon.exe` 60M lệnh): trạng thái CPU/RAM/chẩn đoán và
  `vram.bin` trùng từng byte với V77.

## Chưa kiểm tra
- Chưa build bằng MSVC (các intrinsic dùng là SSE2 chuẩn) và chưa đo trên Windows.
- Chưa chạy game thương mại (chỉ BIOS và các demo trong `examples/`).
- Renderer Direct3D 11 không dùng `gpu_render.cpp` để vẽ nên không hưởng lợi.
- Không đụng tới CPU/JIT. JIT vẫn chậm hơn trình thông dịch như ghi chú ở V77.
