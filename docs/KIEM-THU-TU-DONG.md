# Kiểm thử tự động PoC

Trên máy chạy source và Docker Engine, tại thư mục dự án chạy `make test-auto`. Lệnh build chương trình, khởi chạy OPA tạm với dữ liệu thiết bị giả lập, thực hiện 5 kịch bản và ghi báo cáo JSON duy nhất vào `runtime/test-reports/`. OPA tạm được dừng khi hoàn tất; dữ liệu thiết bị và OPA đang sử dụng không bị sửa. Python 3, Docker Engine và các công cụ build của dự án phải sẵn sàng; Docker cần có sẵn hoặc tải được image `openpolicyagent/opa:1.5.1-static`. Windows cần Python Launcher (`py -3`).

Kết quả 5 kịch bản kiểm tra chính sách thông qua PolicyClient và OPA, không mô phỏng toàn bộ giao diện hay máy thật. TC-04 đưa vào mức xác thực 2 đã đạt, không thử quá trình cấp, gửi và nhập mã MFA. TC-03 dùng mã thiết bị không đăng ký trong dữ liệu thử; TC-05 dựa trên chính sách hiện hành, không suy ra rằng mọi admin có thể đọc mọi tài liệu.

Trên Windows máy khách có Python 3 và bản source tương ứng, mở PowerShell trong thư mục source và chạy `py -3 tests/automation_test.py --client http://IP-MAC:8020`, thay IP-MAC bằng IPv4 thực tế. Kết quả kiểm tra endpoint health và trang đăng nhập HTTP, không xác nhận vai trò, thiết bị, MFA hay quyền đọc tài liệu. Không cần chạy `make run` trên máy khách. Cần kiểm thử bổ sung trên máy thật cho các luồng này.
