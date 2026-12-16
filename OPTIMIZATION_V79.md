# V79: JIT (cache âm tính, bộ nhớ mã, bảng khối) và idle-skip qua vòng poll thanh ghi CD ổn định

## Thay đổi
- `src/jit.hpp`: `Jit::get()` có đường tra cứu âm tính nhanh (PC đã biết quá ngắn, cùng từ lệnh đầu); bộ nhớ mã 1 MiB -> 4 MiB;
  bảng khối 4096 -> 65536 ô.
- `src/core.cpp`:
  - byte đọc CD 0x1f801803 (interrupt enable/flag, không tác dụng phụ) thành "đọc MMIO thuần" ở `pure_mmio_read` và `fast_pure_mmio`.
  - idle-skip trong `run_fast` giữ snapshot qua lần đọc byte CD 0x1f801800/0x1f801803 (chỉ đổi ở sự kiện thiết bị hoặc khi ghi);
    thêm bộ đếm `paid` để đo chu kỳ vòng lặp khi `ticks` bị reset giữa vòng. Timer, GPUSTAT, SPU, I_STAT/I_MASK vẫn hủy snapshot.

## Đo (Linux, GCC 13.3, 1 nhân, Release + LTO, trung vị, BIOS SCPH-101 v4.5)
| Workload (JIT tắt) | V78 | V79 |
|---|---|---|
| catch_stars.exe | 45 MIPS | 1129 MIPS (38,7M/40M lệnh được idle-skip; MIPS tính cả lệnh bỏ qua) |
| BIOS+catch_stars.cue, BIOS | ~112-118 | ~115 (trong nhiễu) |
| dma_polygon, JIT bật | 153 | 172 (JIT tắt: 210) |

## Đã kiểm tra
- Hash trạng thái (bỏ dòng thời gian rasterizer của host) trùng chế độ tham chiếu `--fast-run off` ở BIOS, BIOS+cue, catch_stars.exe,
  dma_polygon.exe và 11 số bước lẻ cho catch_stars.exe/cue.
- ctest: 57/63 đạt (gồm cpu_run_equivalence_tests, cpu_fast_path_tests, cpu_idle_skip, jit_tests).

## Chưa kiểm tra
- 6 test chưa build: timer_tests, video_tests, xa_audio_tests, ps1_v51_tests, wav_writer_tests, video_recorder_tests.
- Chưa build MSVC/Windows, chưa chạy game thương mại (GTA 2 chưa kiểm chứng), chưa có unit test riêng cho idle-skip qua CD.
- JIT vẫn chậm hơn trình thông dịch ở vòng lặp ngắn (dma_polygon 172 so với 210).
