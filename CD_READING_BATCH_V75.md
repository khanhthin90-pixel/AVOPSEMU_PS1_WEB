# V75 - gom tick khi CD đang đọc đĩa (Linux CLI, đo bằng BIOS SCPH1001 + Rascal USA Demo)

## Đo trước khi sửa
Mẫu stack bằng gdb (110 mẫu, 3 tỷ lệnh, build Release): `Cpu::run_fast` 27%, `Gpu::fragment` 11%, `step_impl` 9%, `Bus::devices_quiet` 6%,
`Cdrom::tick` 5%, `Bus::tick_impl` 5%. `GPU host rasterizer` = 7,2 s / 35,2 s (~20%).
Đếm lý do `devices_quiet()` trả false (200 triệu lệnh đầu): 40,0 / 47,6 triệu lần là do `cd.reading`. Cả 1,5 tỷ lệnh: `exact` = 235 triệu (16%).

## Thay đổi (src/core.cpp, src/core.hpp)
Khi CD đang `reading`, `Cdrom::tick()` chỉ làm `sector_delay--` cho tới tick làm nó về 0 (tick đó cũng nạp sector). Trước đây mọi tick
trong lúc đọc đều là tick chính xác đầy đủ. Giờ `devices_quiet()` coi CD là yên tĩnh khi `sector_delay>1` và không có FIFO cần nạp
(`cd_countdown_only()`); `quiet_span()` bị chặn ở `sector_delay-1`; các đường gộp (`tick_timers_batch`, `advance_quiet_known`,
`tick_impl<true>`) trừ `sector_delay`. Vòng trong của `tick_timers_batch` thoát ra khi tới tick sector để đánh giá lại.

## Kiểm chứng
- Trạng thái đầy đủ (`--stats`) bằng nhau từng bit với `step()` của bản V74 (`--fast-run off`) ở 93,8 triệu, 200 triệu, 500 triệu và 1 tỷ lệnh.
- Lần sửa đầu sai 6 chu kỳ, lần hai sai 1 chu kỳ (sector được nạp ở chính tick làm sector_delay về 0). Tìm bằng chia đôi số lệnh.
- Test mới `cd_reading_batch_tests`: so `tick_timers_batch` với từng tick đơn, và `Cpu::run` với `step()`, qua hàng trăm ranh giới sector.
  Đối chứng âm: bản off-by-one làm test fail; bản V74 gốc và bản mới đều pass.
- `ctest`: toàn bộ test đạt.

## Hiệu năng (g++ 13.3 Release, VM 2 vCPU dùng chung, xen kẽ 3 lần, 1 tỷ lệnh đầu của Rascal)
| | V74 | V75 |
|---|---|---|
| thời gian | 17,5 / 17,7 / 18,2 s | 11,0 / 10,8 / 11,3 s |
| MIPS | 57 / 56 / 55 | 91 / 93 / 88 |
| số lệnh chạy chính xác (`exact`) | 169 triệu | 51 triệu |

Chỉ áp dụng khi CD đang đọc (boot, load). Không đổi GPU, SPU, timing. Chưa đo gameplay đã load xong; ở đó GPU rasterizer là phần lớn nhất kế tiếp.

# V75b - rasterizer tam giác có texture chuyên biệt hóa (src/gpu_render.cpp)

Đo bằng Rascal (BIOS SCPH1001), 4 tỷ lệnh: ~1,38 tỷ pixel texture; 51% là 4bpp Gouraud đục có dither, 30% là 15bpp flat đục có dither.
Đường mới `render_textured_fast<Depth,Raw,Semi,Dither,Flat>`: không rẽ nhánh theo chế độ trong vòng pixel, nội suy int32 (chính xác vì r<area<2^21,
nội suy trong [0,255]), vòng pixel tách riêng `noinline` để không tràn thanh ghi, VRAM/mask/blend nạp một lần. Tam giác có u/v ngoài [0,255] hoặc
area>=2^21 dùng đường cũ (`render_textured_triangle_generic`). `blank` (draw_mode bit 11) thoát sớm vì mọi texel = 0.
Đo (3 tỷ lệnh, xen kẽ 2 lượt, V75 chỉ-CD vs bản mới): rasterizer 17,6/18,1 s -> 14,5/14,2 s (-19%); tổng 51,1/54,1 s -> 46,4/48,9 s.
VRAM sau 3 tỷ và 4 tỷ lệnh trùng từng byte; `gpu_raster_equivalence_tests` (1800 so sánh VRAM đầy đủ) và toàn bộ ctest đạt.
Lưu ý: benchmark tổng hợp `ps1_gpu_benchmark` nhiễu theo bố cục mã (ca Gouraud không texture, mã không đổi, lệch ~18%), ca "textured Gouraud"
15bpp không dither chậm hơn bản cũ (~61 -> ~82 ms) dù workload thật nhanh hơn. Dùng Rascal làm tiêu chuẩn; chưa tối ưu thêm ca tổng hợp đó.

# V75c - gom tick cho mọi bộ đếm ngược của CD và SIO (core.cpp, cdrom.hpp, sio.hpp)

Lấy mẫu gameplay lại (sau V75b): CPU `run` 68% bao gồm con; `step_impl<false,false>` (tick chính xác) ~31%, dù chỉ ~5% lệnh chạy chính xác.
Đếm lý do `devices_quiet()` sai (4 tỷ lệnh, 177 triệu lần gọi): SIO 36,5 triệu, CD `response_delay` 21,4 triệu, `irq_delay` 3,1 triệu.
Thay điều kiện cứng bằng `Cdrom::quiet_ticks()` / `Sio::quiet_ticks()`: số tick kế tiếp chỉ đếm ngược (mọi bộ đếm còn >= 1 sau đó; tick làm bộ đếm
về 0 và bắn sự kiện, ACK, IRQ, nạp sector, hoàn tất truyền vẫn chạy chính xác). `quiet_advance(n)` áp dụng n tick đếm ngược. `Bus::quiet_span` lấy min.
Chú ý: khi `response_delay>1`, `Cdrom::tick()` trả về sớm nên `events`/`pending`/`busy` không ảnh hưởng; điều kiện cũ (events phải rỗng) khiến
trường hợp phổ biến nhất không bao giờ được gom. Test mới bắt được lỗi lệch bound 1 tick ở `response_delay`, `irq_delay`, SIO `tx_delay`, SIO ack.
Trạng thái đầy đủ bằng V74 `step()` ở 93,8 triệu, 700 triệu lệnh; bằng V74 `run()` ở 3 tỷ lệnh (VRAM và 0 dòng `--stats` khác; 61.980 lần truyền SIO).
Chạy chính xác: 420 triệu -> 86 triệu lệnh (3 tỷ). Thời gian 3 tỷ lệnh Rascal (2 tiến trình chạy song song, cùng điều kiện): 64,8 s -> 47,4 s (tính cả V75 và V75b).
Chưa gom: CD `reading` khi flag đang chờ ack với sector_delay=0, và các tick DMA đang hoạt động.

# V76 - SSE2 cho rasterizer tam giác có texture đục (src/gpu_render.cpp)

Lấy mẫu theo dòng (220 mẫu, Rascal ~5 tỷ lệnh): nhân màu với texel ~18%, tra texel ~14%, `Lane::next` ~12%, đóng gói/dither/mask phần còn lại của rasterizer (~40% tổng).
`run_span` nay xử lý 8 pixel một lần khi đầu ra là không-raw, không semi (đường phổ biến nhất): texel và nội suy vẫn được tạo tuần tự bằng mã vô hướng,
còn nhân màu, dither (cộng rồi kẹp 0..255), đóng gói RGB555, kiểm tra mask (bit 15) và ghi chạy trên làn 16 bit SSE2 (mullo/srli/min/max, blend bằng mask).
Nguồn tham khảo: psx-spx (GPU: ma trận dither, bão hòa 00h..FFh rồi chia 8, GP0(E6h) mask), hướng SIMD cho rasterizer phần mềm cũng có trong DuckStation (`gpu_sw_rasterizer_avx2.cpp`).
Thứ tự đọc/ghi: vô hướng ghi từng pixel rồi mới đọc texel pixel kế; vector đọc 8 texel rồi mới ghi 8 pixel. Hai cách chỉ giống nhau khi vùng vẽ không chồng
texture page hoặc CLUT, nên `vector_ok` kiểm tra chồng lấn (khoảng bảo thủ) và nếu chồng thì cả tam giác dùng đường vô hướng.
Không có SSE2 (`__SSE2__` chưa định nghĩa) thì chỉ có đường vô hướng (đã kiểm tra biên dịch).
Test mới (trong `gpu_raster_equivalence_tests`): 900 ca phản hồi (texture page / CLUT trùng vùng vẽ, mọi độ sâu, flat/Gouraud, dither, mask). Đối chứng âm: sai dịch bit, bỏ
kiểm tra mask, sai pha dither, bỏ kiểm tra chồng lấn đều làm test fail.
Đo: Rascal 3 tỷ lệnh, xen kẽ 2 lượt (V75c -> V76): rasterizer 15,3/15,0 s -> 11,7/11,3 s (-24%); tổng 49,7/47,5 s -> 44,9/43,1 s (-9%). VRAM và `--stats` giống hệt.
ps1_gpu_benchmark (min của 6, so với V74): textured Gouraud 70,5 -> 48,0 ms; textured modulated 52,0 -> 32,6 ms. Ca Gouraud không texture (mã không đổi) lệch +20% do bố cục mã, như đã ghi ở V75b.
