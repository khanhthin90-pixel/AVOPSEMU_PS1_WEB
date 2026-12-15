# AVOPSEMU PS1 — Visual Studio 2022

Cài workload **Desktop development with C++** và **C++ CMake tools for Windows**, cùng **Qt 6** (thành phần Widgets, ví dụ msvc2022_64). Đặt biến môi trường `QT_ROOT_DIR` trỏ tới thư mục Qt, ví dụ `C:\Qt\6.x.x\msvc2022_64`.

Mở thư mục có CMakeLists.txt → preset **windows-release** → Startup Item **AVOPSEMU.exe** (target `avopsemu_qt`) → Ctrl+F5. Dùng Release x64 để chơi thử; Debug chậm hơn nhiều.

Hoặc mở Developer PowerShell tại thư mục dự án:

```powershell
cmake -S . -B build-vs -G "Visual Studio 17 2022" -A x64 -DCMAKE_PREFIX_PATH="%QT_ROOT_DIR%"
cmake --build build-vs --config Release --target avopsemu_qt
.\build-vs\Release\AVOPSEMU.exe
```

Solution tạo mới là `build-vs/AVOPSEMU_PS1.sln`. Target `avopsemu_qt` xuất ra AVOPSEMU.exe (giao diện Win32/GDI cũ và target `pslab` đã bị gỡ). Không chạy EXE cũ từ thư mục build cũ. Nếu CMake giữ tên solution cũ, tạo một thư mục build mới.

Nạp BIOS → Mở đĩa → Boot đĩa → Chạy. Dùng F5 để chạy/tạm dừng, F9 để xem debugger, F11 để ẩn/hiện thanh bên. Thoát chế độ rạp cũng có trong menu Hiển thị.

Kiểm thử lõi:

```powershell
cmake --build build-vs --config Release
ctest --test-dir build-vs -C Release --output-on-failure
```

Nguồn C++17; giao diện duy nhất là Qt 6 Widgets (cần Qt, không cần SDL/NuGet). Chỉ build lõi/test không cần Qt: thêm `-DAVOPSEMU_QT=OFF`. Chưa kiểm chứng build hoặc UI Windows tại môi trường tạo bản cập nhật này.
