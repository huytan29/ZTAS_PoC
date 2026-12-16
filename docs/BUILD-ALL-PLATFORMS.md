# Chuẩn bị và build source ZTAS

Bộ này chuẩn bị và build **source C++**, không cài đặt hệ thống vào các máy khách. Các máy khách chỉ truy cập server không cần build source. Lần đầu cần Internet để tải vcpkg và các thư viện `cpp-httplib`, `nlohmann-json`, OpenSSL, SQLite. Kết quả nằm trong `build/<hệ điều hành>/`. Không sao chép file thực thi giữa macOS, Windows và Linux hoặc giữa x64 và ARM64.

## macOS Apple Silicon và Intel

Thực hiện thủ công một lần: cài Xcode Command Line Tools bằng `xcode-select --install`, hoàn tất hộp thoại; cài Homebrew theo https://brew.sh/ và bảo đảm `brew` chạy trong Terminal. Sau đó tại thư mục Source:

```sh
sh scripts/setup-build.sh
```

Script dùng Homebrew cài công cụ cần thiết, rồi `make build` tự chọn `arm64-osx` hoặc `x64-osx`, tải thư viện qua vcpkg và biên dịch. Các lần sau dùng `make build`.

## Ubuntu/Debian x86-64 và ARM64

Trong Terminal tại thư mục Source:

```sh
sh scripts/setup-build.sh
```

Script yêu cầu mật khẩu sudo để cài trình biên dịch và công cụ từ apt; vcpkg tải các thư viện và `make build` tự chọn `x64-linux` hoặc `arm64-linux`. Các lần sau dùng `make build`. Nếu bản phân phối không dùng apt, tự cài compiler C++17, CMake >= 3.20, Git, curl, zip, unzip, tar, pkg-config, ninja, autoconf, automake, libtool và nasm, rồi chạy `make build`.

## Windows x64

Thực hiện thủ công một lần: cài Git for Windows và CMake (cho vào PATH), cài MSYS2. Mở **MSYS2 MinGW 64-bit** và cài toolchain:

```sh
pacman -Syu
```

Nếu MSYS2 yêu cầu đóng cửa sổ sau cập nhật, mở lại MinGW 64-bit, rồi:

```sh
pacman -S --needed mingw-w64-x86_64-toolchain
```

Mở CMD tại thư mục Source, chạy:

```bat
scripts\setup-build-windows.cmd
```

Script kiểm tra công cụ và gọi `mingw32-make build`, tự tải vcpkg và thư viện. Các lần sau dùng `mingw32-make build`. Cấu hình Windows hiện là **x64 MinGW**; Windows ARM64 chưa được xác minh và không được coi là hỗ trợ native.

## Các bước chạy thử cần làm riêng

- `make build` chỉ biên dịch; không tự khởi động hệ thống. Để chạy PoC cần Docker Engine/Compose và image OPA; trên macOS/Windows cài và mở Docker Desktop thủ công.
- Cấu hình HTTPS/Caddy, chứng chỉ CA, tên miền và firewall cần thực hiện theo tài liệu triển khai của dự án. Không tự cài CA hoặc thay đổi firewall khi build.
- Trên macOS và Linux, cài Caddy và khởi động Docker Engine có Compose trước khi chạy `make run`. Trên Linux headless, lệnh in URL đăng nhập ra terminal. Truyền `ZTAS_OPEN_BROWSER=0` để chạy qua SSH mà không mở trình duyệt.
- Chế độ demo hiện tại dùng HTTP: chạy `make stop` một lần để dừng Caddy/phiên cũ, rồi `make run`. Cả admin trên server và máy khách mở `http://<IP-LAN-server>:8020/` do lệnh in ra; admin chỉ đăng nhập từ chính máy server. Không chạy `make deploy-https` hay các bộ cài HTTPS cũ cho chế độ này. Chỉ dùng mạng lab và dữ liệu giả lập; HTTP không mã hóa. Trình duyệt trên máy khách vẫn phải kết nối được tới cổng TCP 8020.
- Mục Máy chủ ZTAS trên dashboard hiển thị cấu hình của host. Trên Linux, danh sách GPU PCI dùng `lspci` từ gói `pciutils`; máy ảo hoặc container có thể chỉ thấy thiết bị ảo hoặc không có GPU.
- Nếu cấu hình build cũ dùng toolchain khác, tạo thư mục build riêng hoặc kiểm tra CMake cache trước khi tự xóa. Không xóa dữ liệu dự án, credentials hoặc thư mục build khác.
