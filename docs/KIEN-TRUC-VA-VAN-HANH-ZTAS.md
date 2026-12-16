# Tài liệu kỹ thuật ZTAS PoC

**Bản mã tham chiếu** `a71df7b` · **Ngày đối chiếu** 13/12/2026

ZTAS PoC kiểm soát truy cập tài liệu dựa trên tài khoản, thiết bị, vùng mạng, đơn vị, nhiệm vụ và mức xác thực. Tài liệu này dành cho người triển khai lab, quản trị viên và người bảo trì mã nguồn. Các luồng dưới đây bám theo code và policy tại bản mã tham chiếu.

## Mục lục

1. [Kiến trúc và ranh giới hệ thống](#1-kiến-trúc-và-ranh-giới-hệ-thống)
2. [Cấu trúc mã nguồn](#2-cấu-trúc-mã-nguồn)
3. [Tài khoản, thiết bị và phiên](#3-tài-khoản-thiết-bị-và-phiên)
4. [Quyết định truy cập và MFA](#4-quyết-định-truy-cập-và-mfa)
5. [Tài liệu, audit và kiểm kê](#5-tài-liệu-audit-và-kiểm-kê)
6. [Bản đồ API](#6-bản-đồ-api)
7. [Cấu hình và triển khai](#7-cấu-hình-và-triển-khai)
8. [Kiểm thử và xử lý sự cố](#8-kiểm-thử-và-xử-lý-sự-cố)
9. [Phạm vi và giới hạn của PoC](#9-phạm-vi-và-giới-hạn-của-poc)

## 1. Kiến trúc và ranh giới hệ thống

Core là chương trình C++17 chạy trực tiếp trên máy chủ. Caddy tiếp nhận HTTPS phía máy khách. OPA chạy trong Docker, nạp Rego và dữ liệu policy. Core lấy ngữ cảnh từ yêu cầu HTTP, gọi OPA lấy quyết định rồi thực thi quyết định trước khi trả dữ liệu. Dashboard và các trang tài khoản, kết nối thiết bị, tài liệu, nhật ký dùng HTML, CSS và JavaScript do Core phục vụ.

```mermaid
flowchart LR
    B["Trình duyệt quản trị hoặc máy khách"] -->|"HTTPS ztas.ptit:8443 mặc định"| C["Caddy trên host"]
    C -->|"HTTP loopback 8020"| S["ZTAS Core trên host"]
    S -->|"HTTP loopback 8181"| O["OPA trong Docker"]
    O --> P["Rego và dữ liệu policy"]
    S --> D["SQLite và tệp tài liệu"]
    S --> J["JSON tài khoản, thiết bị và trạng thái"]
    S --> A["Audit JSONL"]
    S --> I["Kiểm kê phần cứng máy chủ"]
```

| Thành phần | Kết nối hoặc đầu vào | Trách nhiệm |
| --- | --- | --- |
| Caddy | TCP `8443` mặc định. Windows có bộ chọn cổng khi chạy hoặc deploy | TLS với CA nội bộ, reverse proxy tới Core |
| Core | TCP `8020`. Script chạy bind `127.0.0.1` | HTTP API, xác thực và quản lý phiên, điều phối OPA, thực thi truy cập |
| OPA | Docker publish `127.0.0.1:8181` | Đánh giá Rego dựa trên input do Core tạo và policy hiện hành |
| Locator | UDP `8021` mặc định | Hỗ trợ phát hiện server trong LAN |
| Trình duyệt | HTTPS tới Caddy | Web UI, đăng ký trình duyệt, xem tài liệu hoặc thực hiện tác vụ quản trị |

`client_source_ip()` lấy IP từ kết nối TCP. Khi peer là loopback và `ZTAS_TRUST_LOOPBACK_PROXY` bật, hàm dùng địa chỉ IPv4/IPv6 hợp lệ đầu tiên trong `X-Forwarded-For`. Quy trình triển khai đặt Caddy và Core cùng host để kiểm soát đường đi này. Máy khách cần phân giải `ztas.ptit` và tin cậy CA của đúng server.

Đọc thêm [Makefile](../Makefile), [Docker Compose](../docker-compose.yml), [Caddyfile](../deploy/Caddyfile.https.local.example) và [điểm vào Core](../src/main.cpp).

## 2. Cấu trúc mã nguồn

| Mô-đun | Điểm đọc | Trách nhiệm |
| --- | --- | --- |
| HTTP và điều phối | [src/main.cpp](../src/main.cpp) | Đọc biến môi trường, tạo service, khai báo route, kiểm tra request, trả HTTP response |
| Danh tính | [AuthService](../src/identity/auth_service.cpp) | PBKDF2, xác thực tài khoản và Account Key, quản lý đơn vị/nhiệm vụ, tạo và xác minh token |
| MFA | [MfaService](../src/identity/mfa_service.cpp) | Challenge, mã do quản trị viên cấp, số lần sai, thu hồi và khóa thiết bị |
| Nhận diện thiết bị | [DeviceRegistry](../src/device/device_registry.cpp) | Kiểm tra Device Key, IP cho phép, browser proof và khôi phục ngữ cảnh đọc |
| Vòng đời thiết bị | [DeviceManagementService](../src/device/device_management_service.cpp), [DeviceDiscoveryService](../src/device/device_discovery_service.cpp), [EnrollmentCodeService](../src/device/enrollment_code_service.cpp) | Ghi nhận yêu cầu, cấp và tiêu thụ mã ghi danh, phê duyệt, cấp lại khóa, thu hồi, chặn |
| Phân quyền | [AccessService](../src/authorization/access_service.cpp), [PolicyClient](../src/policy/policy_client.cpp), [access_types.hpp](../include/ztas/authorization/access_types.hpp) | Chuẩn hóa input, gọi OPA, ghi audit, trả kết quả cho handler |
| Dữ liệu | [SecureDataStore](../src/data/secure_data_store.cpp), [AuditLogger](../src/audit/audit_logger.cpp) | SQLite cho phân vùng và tài liệu mẫu, audit JSONL theo ngày |
| Kiểm kê host | [server_inventory.cpp](../src/system/server_inventory.cpp) | Đọc cấu hình máy chủ trên Windows, macOS hoặc Linux |
| Giao diện | [web](../web) | `dashboard.js` dùng cho quản trị thiết bị, `accounts.js` quản lý tài khoản, `connect-device.js` gửi yêu cầu kết nối, `documents.js` xử lý phiên đọc và step-up, `logs.js` xem audit |
| Build và công cụ | [CMakeLists.txt](../CMakeLists.txt), [CMakePresets.json](../CMakePresets.json), [tools](../tools), [scripts](../scripts) | Build `ztas`, `secret_hash_tool`, `provision_devices` và `ztas_scenario_test`, triển khai host và đóng gói client |

Khi lần một lỗi từ giao diện, tìm `fetch(...)` trong JavaScript của trang. Tra route trong `main.cpp`, theo service được gọi và đối chiếu `reason_code` trong Rego hoặc audit. `PERMIT` chỉ là kết quả đánh giá. Handler còn chịu trách nhiệm tìm tệp, đọc SQLite hoặc hoàn tất ghi dữ liệu.

## 3. Tài khoản, thiết bị và phiên

### 3.1 Các loại thông tin xác thực

| Thông tin | Phạm vi và cách sử dụng |
| --- | --- |
| Mật khẩu | Xác thực tài khoản. Core so khớp PBKDF2 hash |
| Account Key | Cấp theo tài khoản để xác thực yêu cầu kết nối thiết bị cùng tên đăng nhập và mật khẩu. Core lưu PBKDF2 hash |
| Enrollment Code | Mã dùng một lần cho quá trình ghi danh. Gắn với profile và tài khoản cấp quyền, có thời hạn |
| Device Key | Cấp theo thiết bị. Luồng client theo header gửi khóa cùng Device ID và Location ID để Core kiểm tra |
| Browser proof | Bí mật gắn với trình duyệt, qua cookie `ZTAS_DEVICE_PROOF`. Core lưu giá trị băm và dùng nó khi phân giải thiết bị đã được cấp |
| Access token | Payload Base64URL kèm chữ ký HMAC. Token có vai trò, mức xác thực và thông tin phiên. Phiên đọc còn chứa Device ID và Location ID |

Token mặc định có hiệu lực tối đa 900 giây và có thể ngắn hơn nếu tài khoản hết hạn sớm hơn. Core xác minh chữ ký và thời hạn, rồi đọc lại tài khoản để kiểm tra role, `credential_version`, thiết bị được gán, đơn vị và nhiệm vụ hiệu lực. Xóa tài khoản hoặc đổi phiên bản thông tin xác thực có hiệu lực khi token được kiểm tra lại. Cookie phiên dùng `HttpOnly` và `SameSite=Strict`. Script HTTPS bật thêm `Secure`.

### 3.2 Đăng ký máy khách bằng trình duyệt

1. Quản trị viên thiết lập mật khẩu ban đầu qua `/setup`, sau đó đăng nhập, tạo tài khoản và cấp Account Key.
2. Máy khách dùng `Client_PoC` để cài CA và cấu hình truy cập. Người dùng mở `/connect-device` rồi gửi tên đăng nhập, mật khẩu và Account Key qua `POST /api/connection-requests`.
3. Backend xác minh thông tin, ghi yêu cầu chờ và giữ ngữ cảnh trình duyệt. Trang kết nối có thể kiểm tra trạng thái để chuyển sang tài liệu sau khi được duyệt.
4. Admin rà soát yêu cầu, IP, tài khoản, trust và vị trí. `POST /api/devices` cấp thiết bị, cập nhật policy và credentials rồi gán thiết bị vào tài khoản theo yêu cầu phê duyệt.
5. Core khôi phục reader context khi nhận diện được thiết bị hợp lệ. Trình duyệt lấy token phiên đọc và dùng token đó khi yêu cầu tài liệu.

Nhánh lab dùng Enrollment Code và client gửi header cũng đi qua API yêu cầu kết nối. Sau khi được cấp, client dùng `X-Device-ID`, `X-Device-Key` và `X-Location-ID` trong yêu cầu tài nguyên cùng token người dùng. Công cụ `provision_devices` giữ khóa đã cấp khi chạy lại trên thiết bị đã có credentials. Admin có tuyến riêng để cấp lại Device Key hoặc phục hồi browser proof.

### 3.3 Kiểm tra lại phiên đọc

`resolve_reader_context()` tìm đúng một thiết bị đang hoạt động, được gán cho tài khoản và có browser proof khớp. Dù nhận tham số IP, hàm hiện phân giải theo browser proof và trạng thái thiết bị. Với phiên đọc đã cấp, handler có thể dùng ngữ cảnh Device ID và Location ID đã ký trong token để xác nhận các cờ thiết bị/IP khi chúng khớp với yêu cầu. Luồng gửi khóa trực tiếp dựa trên kết quả kiểm tra Device Key và IP. Web UI dùng `/api/reader-session-status` để kiểm tra lại tài khoản, browser proof và trạng thái thiết bị định kỳ. Với quản trị viên, `/api/reader-context` còn có ngữ cảnh PoC dự phòng `admin-console` tại `secure-zone`. Quyền tài liệu vẫn do policy quyết định.

Xem [AuthService](../src/identity/auth_service.cpp), [DeviceRegistry](../src/device/device_registry.cpp) và [trang kết nối](../web/assets/connect-device.js).

## 4. Quyết định truy cập và MFA

### 4.1 Đường đi từ request tới quyết định

```mermaid
sequenceDiagram
    participant U as Máy khách
    participant S as Core qua Caddy
    participant P as OPA
    participant A as Quản trị viên
    U->>S: Yêu cầu danh sách hoặc nội dung tài liệu
    S->>S: Xác minh phiên và ngữ cảnh thiết bị
    S->>P: POST input tới endpoint quyết định
    P-->>S: effect, rule_id, reason_code, mức xác thực
    S->>S: Ghi audit decision
    alt PERMIT
        S-->>U: Trả metadata, nội dung hoặc kết quả tải lên
    else DENY
        S-->>U: HTTP 403 kèm lý do
    else STEP_UP
        S-->>U: HTTP 403 kèm challenge
        A->>S: Cấp mã cho challenge
        U->>S: Nộp mã step-up
        S-->>U: Token đã nâng mức xác thực
        U->>S: Yêu cầu lại tài nguyên
        S->>P: Đánh giá lại với mức xác thực mới
        P-->>S: Quyết định mới
    else OPA không trả quyết định hợp lệ
        S-->>U: HTTP 502, dữ liệu bị giữ lại
    end
```

`PolicyClient::decide()` gửi `POST /v1/data/zerotrust/authz/decision`. Input gồm `subject`, `device`, `context`, `resource` và `action`. Device Key thô ở phía Core. OPA nhận cờ `key_verified` và `ip_verified` cùng định danh thiết bị và địa chỉ IP. Một số thao tác quản lý thiết bị còn đồng bộ dữ liệu `devices` tới OPA.

`AccessService::authorize()` ghi `AUTHZ_DECISION` kèm `effect`, `rule_id`, `reason_code` và phiên bản policy. Khi OPA không trả quyết định dùng được, service ghi `AUTHZ_ERROR` với `OPA_UNAVAILABLE` và Core từ chối cung cấp dữ liệu.

### 4.2 Các điều kiện Rego

1. Tồn tại thiết bị, role, tài nguyên và vị trí trong dữ liệu policy.
2. Thiết bị đang đăng ký, trạng thái vòng đời cho phép, khóa và IP đã được Core xác nhận.
3. Tài khoản còn hiệu lực và được gán thiết bị. Vị trí yêu cầu khớp với vị trí đã cấu hình cho thiết bị.
4. Cấp tài liệu có trong `document_levels` của role. Tài liệu dùng chung hoặc thuộc đúng đơn vị, đồng thời nhiệm vụ được gán đáp ứng yêu cầu.
5. Trust của thiết bị và cấp vị trí đạt ngưỡng tài nguyên.
6. Mức xác thực đạt ngưỡng thì `PERMIT`. Chỉ thiếu mức xác thực sau khi qua các điều kiện còn lại thì `STEP_UP`.

Danh sách trên mô tả nhóm điều kiện. Khi chẩn đoán một yêu cầu cụ thể, dùng `reason_code` do phiên bản Rego đang chạy trả về.

| Role | Cấp tài liệu theo policy |
| --- | --- |
| `guest` | 1 |
| `employee` | 1–2 |
| `manager` | 1–3 |
| `engineer` | 1–4 |
| `admin` | 1–2, có các quyền quản trị qua API riêng |
| `business_admin` | 1–5, với các điều kiện đơn vị, nhiệm vụ, thiết bị và MFA tương ứng |

| Phân vùng | Cấp | Đơn vị/nhiệm vụ mẫu | Trust tối thiểu | Cấp vùng tối thiểu | Mức xác thực tối thiểu |
| --- | ---: | --- | ---: | ---: | ---: |
| `public` | 1 | `shared / public` | 1 | 0 | 1 |
| `internal` | 2 | `unit-a / internal-a` | 2 | 1 | 1 |
| `confidential` | 3 | `unit-a / sensitive-a` | 3 | 1 | 2 |
| `secret` | 4 | `unit-a / secret-a` | 4 | 2 | 3 |
| `restricted` | 5 | `unit-a / restricted-a` | 5 | 3 | 5 |

Ví dụ, `employee` thuộc `unit-a` có nhiệm vụ `internal-a` có thể được phép đọc `internal` khi thiết bị và vùng đạt ngưỡng. Cùng role và thiết bị nhưng thuộc `unit-b` sẽ gặp `ORGANIZATION_UNIT_NOT_ALLOWED`. Một `manager` đủ điều kiện đọc `confidential` ở mức xác thực 1 sẽ nhận `STEP_UP`.

Tham chiếu [authz.rego](../policies/authz.rego), [roles.json](../policies/roles.json), [resources.json](../policies/resources.json) và [locations.json](../policies/locations.json).

### 4.3 Vòng đời challenge

1. Core tạo challenge gắn với người dùng, thiết bị, tài nguyên và mức xác thực cần đạt, thời hạn 900 giây.
2. Admin xem hàng chờ và cấp mã. Giao diện người dùng theo dõi trạng thái challenge rồi gửi mã qua `POST /api/step-up`.
3. Core kiểm tra mã và ngữ cảnh, đánh dấu mã đã dùng và cấp token có mức xác thực mới. Yêu cầu tài liệu tiếp theo vẫn được OPA đánh giá.
4. Ba lần nhập sai dẫn tới khóa thiết bị theo cơ chế MFA. Admin có thể thu hồi challenge hoặc mở khóa thiết bị. Challenge nằm trong bộ nhớ của Core. Danh sách khóa thiết bị được ghi ra tệp để nạp lại sau khi khởi động.

Tham chiếu [MfaService](../src/identity/mfa_service.cpp) và [giao diện tài liệu](../web/assets/documents.js).

## 5. Tài liệu, audit và kiểm kê

| Dữ liệu | Vị trí mặc định | Đọc và cập nhật |
| --- | --- | --- |
| Tài khoản, đơn vị, nhiệm vụ, phiên bản credentials | `data/users.json` | AuthService |
| Trust, thiết bị, vùng, role và tài nguyên | `policies/*.json` | OPA, Core và công cụ quản trị theo từng tệp |
| Credential theo thiết bị | `data/device_credentials.json` | DeviceRegistry, quản trị vòng đời và provisioning |
| Yêu cầu chờ, mã ghi danh, cấu hình MAC, khóa MFA | `data/pending_devices.json`, `data/enrollment_codes.json`, `data/device_security_settings.json`, `data/mfa_device_locks.json` | Các service tương ứng |
| Phân vùng và tài liệu mẫu | `data/ztas.db` | SQLite qua SecureDataStore |
| Tệp người dùng tải lên | `data/documents/<zone>/` | Handler upload/list/download |
| Audit tự động theo ngày | `data/logs/YYYY-MM-DD.jsonl` | AuditLogger, thời hạn giữ mặc định 5 ngày |
| Bản audit lưu theo yêu cầu | `data/saved-logs/` | Admin gọi API lưu nhật ký theo ngày |
| Cấu hình vận hành và khóa cấp phát | `runtime/ztas.env`, `runtime/devices/`, `runtime/Caddyfile` và `runtime/caddy-data/` | Makefile, script provisioning và Caddy |

Upload nhận multipart gồm `zone_id` và `document`. Tệp phải có tên hợp lệ, khác rỗng và tối đa 25 MiB. Handler yêu cầu phiên đọc gắn với thiết bị, đánh giá quyền với `action = "write"` rồi ghi vào phân vùng. Tệp trùng tên có thể được thay thế. Danh sách tệp lấy từ filesystem. Các route tài liệu mẫu lấy nội dung từ SQLite.

Audit dùng JSONL để ghi sự kiện đăng nhập, đăng ký, cấp quyền, quyết định OPA, MFA và thao tác tài liệu. Khi đối chiếu một phiên lab, dùng thời gian, username, Device ID, Resource ID và Rule ID. Quyết định `PERMIT` và sự kiện tải tệp thành công có ý nghĩa khác nhau.

`GET /api/server-inventory` dành cho admin, trả tên host, OS, phiên bản, kiến trúc, CPU, RAM và danh sách GPU mà host nhìn thấy. Backend cache snapshot 30 giây. Windows lấy dữ liệu qua CIM, macOS dùng `uname`, `sysctl` và `system_profiler`, Linux dùng `/etc/os-release`, `/proc`, `/sys` và `lspci` khi có. Dashboard hiển thị cấu hình máy **đang chạy Core**. Máy khách hiện gửi ngữ cảnh trình duyệt và thông tin kết nối phục vụ ghi danh.

Đọc thêm [SQLite store](../src/data/secure_data_store.cpp), [audit logger](../src/audit/audit_logger.cpp) và [bộ thu thập host](../src/system/server_inventory.cpp).

## 6. Bản đồ API

| Nhóm | Route tiêu biểu | Điều kiện chính |
| --- | --- | --- |
| Vận hành | `GET /health` | Kiểm tra đáp ứng của Core và trạng thái SQLite |
| Thiết lập | `GET /api/setup/status`, `POST /api/setup/admin-password` | Luồng thiết lập mật khẩu admin ban đầu |
| Phiên | `POST /api/login`, `POST /api/reader-login`, `GET /api/me`, `POST /api/logout` | Xác thực theo loại phiên |
| Ghi danh | `POST /api/connection-requests` | Account Key cùng mật khẩu hoặc Enrollment Code theo nhánh |
| Ngữ cảnh | `GET /api/reader-context`, `GET /api/reader-session-status` | Token và điều kiện nhận diện theo route |
| Quản trị thiết bị | `GET /api/device-requests`, `GET /api/device-inventory`, `POST /api/devices`, `POST /api/devices/block`, `DELETE /api/devices` | Admin |
| Quản trị tài khoản | `GET /api/users`, `POST /api/users`, `PUT /api/users/document-permissions`, `POST /api/user-device-assignments` | Admin |
| Metadata phân vùng | `GET /api/data-zones` | Phiên hợp lệ |
| Tài liệu | `GET /api/document-files/{zone}`, `GET /documents/{zone}/{filename}`, `POST /api/data-zones/upload` | Phiên hợp lệ, ngữ cảnh thiết bị và quyết định OPA |
| Step-up | `GET /api/mfa-challenges/{id}`, `POST /api/step-up` | Phiên và challenge phù hợp |
| Quản trị MFA | `GET /api/mfa-requests`, `POST /api/mfa-requests/{id}/code`, `POST /api/mfa-device-locks/{id}/unlock` | Admin |
| Kiểm kê và nhật ký | `GET /api/server-inventory`, `GET /api/audit`, `POST /api/audit/save` | Admin |

`401` thường chỉ phiên hoặc thông tin xác thực không hợp lệ. `403` có thể là thiếu quyền, thiếu ngữ cảnh hoặc yêu cầu step-up. `423` thể hiện khóa MFA trên các route tài liệu có kiểm tra khóa. `502` cho biết handler không có quyết định OPA dùng được. Đọc JSON `error`, `effect` và `reason_code` để phân biệt các trường hợp. Bản khai route và payload cụ thể nằm trong [src/main.cpp](../src/main.cpp).

## 7. Cấu hình và triển khai

| Biến | Mục đích |
| --- | --- |
| `APP_TOKEN_SECRET` | Bí mật ký token, tối thiểu 32 ký tự. Target `env` tạo giá trị riêng nếu chưa có `runtime/ztas.env` |
| `ZTAS_BIND_ADDRESS` | Địa chỉ bind Core. Script triển khai dùng `127.0.0.1` |
| `ZTAS_SECURE_COOKIES` | Thêm thuộc tính `Secure` vào các cookie được cấu hình cho TLS |
| `ZTAS_TRUST_LOOPBACK_PROXY` | Điều khiển việc đọc `X-Forwarded-For` từ peer loopback |
| `OPA_HOST` | Host OPA, mặc định `127.0.0.1`. PolicyClient dùng TCP `8181` |
| `ZTAS_LOCATOR_PORT` | Cổng UDP locator, mặc định `8021` |
| `ZTAS_HTTPS_PORT` | Chọn cổng HTTPS cho luồng Windows và chuyển cổng vào gói máy khách |
| `ZTAS_OPEN_BROWSER` | Dùng `0` để `make run` trên macOS/Linux in URL mà không gọi trình duyệt |
| `USERS_FILE`, `DATA_STORE_FILE`, `DOCUMENT_STORAGE_DIRECTORY`, `AUDIT_LOG_DIRECTORY` | Đổi vị trí dữ liệu Runtime khi cần tách môi trường |

### Windows

Chuẩn bị CMake, MinGW-w64, Docker Desktop và Git. Mở CMD có quyền Administrator tại thư mục repo:

```cmd
mingw32-make deploy
```

Chọn cổng trong danh sách khả dụng. Script dùng cổng đã chọn cho Caddy, firewall, URL đăng nhập và gói client. Kiểm tra ví dụ dưới đây với cổng thực tế:

```cmd
curl.exe --fail --ssl-no-revoke https://ztas.ptit:8443/health
```

### macOS và Ubuntu/Debian

Chuẩn bị Caddy, Docker Engine/Compose và công cụ build của hệ điều hành. Cài phụ thuộc bằng script khi thiết lập lần đầu, rồi truyền IPv4 LAN của server:

```sh
sh scripts/setup-build.sh
make deploy-https ZTAS_SERVER_IP=192.168.2.10
curl --fail https://ztas.ptit:8443/health
```

Trên macOS, deploy cài trust CA vào System Keychain. Trên Ubuntu/Debian, deploy dùng `update-ca-certificates`. Nếu cấu hình firewall phía Linux, cho phép cổng HTTPS đang dùng và UDP locator từ mạng lab theo nhu cầu.

Sau deploy, phân phối nguyên thư mục `Client_PoC` để trình cài đọc được CA và cấu hình. Máy khách cài CA, phân giải hostname rồi dùng giao diện `/connect-device`. Các file `runtime/devices/<id>.env` chứa khóa thô của từng thiết bị, cần được quản lý riêng với bundle trình duyệt thông thường.

Xem [README triển khai](../README.md), [build đa nền tảng](BUILD-ALL-PLATFORMS.md) và [gói cài máy khách](../scripts/README-client-tools.md).

## 8. Kiểm thử và xử lý sự cố

### 8.1 Trình tự xác minh

1. Build bằng `make build` hoặc `mingw32-make build`. Kiểm tra executable dưới `build/<platform>/`.
2. Xác minh riêng OPA tại `http://127.0.0.1:8181/health`, Core tại `http://127.0.0.1:8020/health` và HTTPS qua hostname/cổng client. `/health` của Core không truy vấn OPA.
3. Chạy `make scenario-test` hoặc `mingw32-make scenario-test` để đánh giá năm input mẫu qua OPA. Công cụ ghi kết quả vào `runtime/test-reports/scenario-report.json` theo Makefile.
4. Kiểm tra tích hợp qua trình duyệt với tài khoản lab. Gửi yêu cầu từ một thiết bị mới, duyệt, đọc tài liệu nội bộ, thực hiện step-up cho tài liệu đủ điều kiện và đối chiếu audit.
5. Kiểm tra quyền từ chối bằng tài khoản khác đơn vị hoặc thiết bị chưa được duyệt. Kiểm tra `/api/server-inventory` với phiên admin và phiên chưa xác thực.

| Test OPA | Tình huống mẫu | Kỳ vọng |
| --- | --- | --- |
| TC-01 | Chuyên viên đúng đơn vị, đúng nhiệm vụ, thiết bị tin cậy | `PERMIT / ACCESS_GRANTED` |
| TC-02 | Chuyên viên ngoài đơn vị | `DENY / ORGANIZATION_UNIT_NOT_ALLOWED` |
| TC-03 | Thiết bị chưa có trong danh sách đăng ký | `DENY / DEVICE_NOT_REGISTERED` |
| TC-04 | Quản lý đủ ngữ cảnh và mức MFA cho tài liệu mật | `PERMIT / ACCESS_GRANTED` |
| TC-05 | Admin hệ thống yêu cầu tài liệu cấp hạn chế | `DENY / ROLE_LEVEL_INSUFFICIENT` |

Các kịch bản trên kiểm tra quyết định OPA với input tổng hợp. Luồng browser proof, phê duyệt MFA qua giao diện và việc phân phối CA cần kiểm thử tích hợp riêng. Kết quả thực tế phụ thuộc dữ liệu policy đang nạp, đặc biệt các thiết bị và vị trí tham chiếu trong fixture. [Mã bộ kịch bản](../tools/ztas_scenario_test.cpp)

### 8.2 Chẩn đoán theo lớp

| Triệu chứng | Điểm kiểm tra |
| --- | --- |
| CMake không tìm thấy httplib | Dùng luồng vcpkg được cấu hình trong Makefile. Kiểm tra triplet, toolchain và cache build theo nền tảng |
| Windows linker báo `Permission denied` khi ghi `ztas.exe` | Kiểm tra tiến trình đang giữ executable. Dừng bằng luồng vận hành khi có thể chấp nhận gián đoạn |
| HTTPS không mở dù Core trả `UP` | Đọc `runtime/caddy.stderr.log`, kiểm tra cổng lắng nghe, DNS/hosts và CA. Windows có thể chọn cổng khác nếu `8443` bị giữ |
| Có HTTPS nhưng tài liệu trả `502` | Kiểm tra OPA, Docker Compose, đường loopback `8181` và `OPA_HOST` |
| `READER_DEVICE_CONTEXT_NOT_FOUND` | Kiểm tra tài khoản được gán thiết bị, cookie browser proof, trạng thái thiết bị và IP của kết nối |
| Tài liệu trả `403` | Xem `effect` và `reason_code`. Đối chiếu role, đơn vị, nhiệm vụ, trust và vùng trước khi xử lý step-up |
| Tải lên thành công nhưng không thấy tệp | Kiểm tra đúng server, phân vùng, thư mục dữ liệu hiệu lực và sự kiện upload trong audit |
| Dashboard thiếu GPU | Kiểm tra công cụ kiểm kê và phần cứng mà OS nhìn thấy. Linux cần `lspci` để liệt kê adapter PCI |

Đợt xác minh được ghi nhận ngày 09/12/2026 đã build các target trong container Ubuntu x86-64, xác minh HTTPS sau Caddy và kiểm tra endpoint kiểm kê từ chối truy cập ẩn danh. Đợt đó chưa xác minh triển khai bare metal, trình cài máy khách thật hay build và chạy trên máy macOS thật. Ngày 13/12/2026 tài liệu này được đối chiếu tĩnh với checkout `a71df7b`.

## 9. Phạm vi và giới hạn của PoC

- **Quyền đọc và ghi.** Core gửi `action` khác nhau khi list, read hoặc upload. Rego hiện dùng chung các điều kiện tài nguyên cho các thao tác này. Upload có thêm yêu cầu phiên đọc gắn với thiết bị.
- **Trạng thái giữa các lớp.** Tài khoản, credentials và policy thiết bị nằm ở các kho khác nhau. Khi rà soát một lần cấp phát hoặc thu hồi, đối chiếu bản ghi tài khoản, credentials của Core, dữ liệu OPA và audit.
- **Phiên nâng mức sau restart.** Challenge MFA nằm trong bộ nhớ. Sau khi Core khởi động lại, phiên dựa vào challenge cũ có thể cần xác thực lại. Kho khóa thiết bị có cơ chế lưu xuống tệp.
- **Phạm vi kiểm kê.** Thông tin CPU, RAM và GPU thuộc host hoặc môi trường ảo mà Core nhìn thấy. MAC khai báo là dữ liệu tùy chọn cho quản trị. Quyết định truy cập dựa trên policy và ngữ cảnh xác thực.
- **Mô hình lab.** Makefile quản lý tiến trình Core/Caddy và Compose quản lý OPA. Cấu hình CA, firewall, vòng đời bí mật, sao lưu, phục hồi và kiểm thử trên từng hệ điều hành cần được xác nhận ở môi trường triển khai cụ thể.
