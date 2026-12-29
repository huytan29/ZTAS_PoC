from pathlib import Path
import json, re, subprocess
from datetime import datetime
from PIL import Image, ImageDraw, ImageFont
from docx import Document
from docx.shared import Inches, Pt, Cm, RGBColor
from docx.enum.text import WD_ALIGN_PARAGRAPH
from docx.enum.table import WD_TABLE_ALIGNMENT, WD_CELL_VERTICAL_ALIGNMENT
from docx.oxml import OxmlElement
from docx.oxml.ns import qn

ROOT = Path(r'E:\ZTAS_PoC')
OUT = ROOT / 'tmp' / 'thesis_technical'
OUT.mkdir(parents=True, exist_ok=True)
OUTPUT = OUT / 'Tai_lieu_ky_thuat_ZTAS_PoC_ban_chi_tiet.docx'
doc = Document()
sec = doc.sections[0]
sec.page_width, sec.page_height = Cm(21), Cm(29.7)
sec.top_margin = sec.bottom_margin = Cm(2.2)
sec.left_margin, sec.right_margin = Cm(2.7), Cm(2.2)
styles = doc.styles
for name in ['Normal','Title','Heading 1','Heading 2','Heading 3','Caption']:
    style = styles[name]
    style.font.name = 'Times New Roman'
    style.element.get_or_add_rPr().get_or_add_rFonts().set(qn('w:eastAsia'), 'Times New Roman')
styles['Normal'].font.size = Pt(12)
styles['Normal'].paragraph_format.line_spacing = 1.12
styles['Normal'].paragraph_format.space_after = Pt(4)
for name, size in [('Title',19),('Heading 1',16),('Heading 2',14),('Heading 3',12)]:
    styles[name].font.size=Pt(size); styles[name].font.color.rgb=RGBColor.from_string('172F50')
    styles[name].paragraph_format.keep_with_next=True
    styles[name].paragraph_format.space_before=Pt(7)
    styles[name].paragraph_format.space_after=Pt(4)
styles['Caption'].font.size=Pt(10)
for bottom in styles['Title'].element.xpath('./w:pPr/w:pBdr/w:bottom'):
    bottom.set(qn('w:val'),'nil')
footer=sec.footer.paragraphs[0]; footer.alignment=WD_ALIGN_PARAGRAPH.CENTER
footer.add_run('ZTAS PoC — Tài liệu kỹ thuật   |   ')
field=OxmlElement('w:fldSimple'); field.set(qn('w:instr'),'PAGE'); footer._p.append(field)

def h(text, level=1): doc.add_heading(text,level=level)
def p(text, style=None):
    par=doc.add_paragraph(style=style)
    par.add_run(text)
    par.paragraph_format.widow_control=True
    return par
def bullets(items):
    for item in items: p(item,'List Bullet')
def steps(items):
    for item in items: p(item,'List Number')
def code(s):
    q=doc.add_paragraph(); q.paragraph_format.left_indent=Cm(.4); q.paragraph_format.space_after=Pt(7)
    run=q.add_run(s); run.font.name='Consolas'; run.font.size=Pt(9)
def table(headers, rows):
    t=doc.add_table(rows=1, cols=len(headers)); t.alignment=WD_TABLE_ALIGNMENT.CENTER; t.style='Table Grid'; t.autofit=False
    widths = [3.6, 12.5] if len(headers)==2 else [3.0, 6.7, 6.4] if len(headers)==3 else [16.1/len(headers)]*len(headers)
    for col, width in zip(t.columns, widths): col.width=Cm(width)
    for cell, value in zip(t.rows[0].cells,headers):
        cell.text=str(value)
        tcPr=cell._tc.get_or_add_tcPr(); shd=OxmlElement('w:shd'); shd.set(qn('w:fill'),'DCE8F5'); tcPr.append(shd)
        for r in cell.paragraphs[0].runs: r.bold=True
    trPr=t.rows[0]._tr.get_or_add_trPr(); repeat=OxmlElement('w:tblHeader'); repeat.set(qn('w:val'),'true'); trPr.append(repeat)
    for row in rows:
        cells=t.add_row().cells
        for cell,value in zip(cells,row):
            cell.text=str(value); cell.vertical_alignment=WD_CELL_VERTICAL_ALIGNMENT.TOP
    for row in t.rows:
        for cell, width in zip(row.cells, widths):
            cell.width=Cm(width)
            for para in cell.paragraphs:
                para.paragraph_format.space_after=Pt(3)
                for run in para.runs: run.font.name='Times New Roman'; run.font.size=Pt(10)
def diagram(filename, title, boxes, arrows):
    im=Image.new('RGB',(1600,850),'white'); d=ImageDraw.Draw(im)
    f=ImageFont.truetype(r'C:\Windows\Fonts\arial.ttf',31); fb=ImageFont.truetype(r'C:\Windows\Fonts\arialbd.ttf',35)
    d.text((55,25),title,font=fb,fill='#18314e')
    for x1,y1,x2,y2,text,fill in boxes:
        d.rounded_rectangle((x1,y1,x2,y2),radius=12,fill=fill,outline='#50677f',width=3)
        lines=text.split('\n'); spacing=41; y=(y1+y2-len(lines)*spacing)//2
        for line in lines:
            bb=d.textbbox((0,0),line,font=f); d.text(((x1+x2-(bb[2]-bb[0]))/2,y),line,font=f,fill='#132436'); y+=spacing
    for x1,y1,x2,y2 in arrows:
        d.line((x1,y1,x2,y2),fill='#596d80',width=5)
        if abs(x2-x1)>abs(y2-y1):
            s=1 if x2>x1 else -1; d.polygon([(x2,y2),(x2-15*s,y2-10),(x2-15*s,y2+10)],fill='#596d80')
        else:
            s=1 if y2>y1 else -1; d.polygon([(x2,y2),(x2-10,y2-15*s),(x2+10,y2-15*s)],fill='#596d80')
    im.save(OUT/filename)
    para=doc.add_paragraph(); para.alignment=WD_ALIGN_PARAGRAPH.CENTER; para.paragraph_format.keep_with_next=True
    para.add_run().add_picture(str(OUT/filename),width=Cm(15.7))
    cap=doc.add_paragraph(title,style='Caption'); cap.alignment=WD_ALIGN_PARAGRAPH.CENTER

doc.add_heading('TÀI LIỆU KỸ THUẬT HỆ THỐNG ZTAS PoC',0)
p('Kiến trúc Zero Trust, mã nguồn, dữ liệu, triển khai, kiểm thử và đánh giá')
p('Phiên bản khảo sát: commit a71df7b; ngày lập tài liệu: 10/12/2026. Nội dung phản ánh source tại E:\\ZTAS_PoC ở thời điểm khảo sát.')
p('Đối tượng sử dụng: học viên, người hướng dẫn, người quản trị và người phát triển tiếp nối. Tài liệu trình bày các chức năng được xác định trong mã và tách biệt với kết quả kiểm thử chưa được xác nhận.')
h('Mục lục định hướng')
for x in ['1. Phạm vi và phương pháp khảo sát','2. Công nghệ và cấu trúc source','3. Kiến trúc tổng thể và luồng xử lý','4. Mô hình dữ liệu và lưu trữ','5. Xác thực danh tính và token','6. Thiết bị và vòng đời cấp phát','7. Mô hình quyết định và chính sách Rego','8. Xác thực bổ sung Step-up','9. Quản lý tài liệu và API','10. Triển khai và vận hành','11. Thiết kế và thực hiện kiểm thử','12. Kiểm thử mở rộng','13. Đánh giá và thiếu sót','14. Đề xuất hoàn thiện','15. Kết luận kỹ thuật','16. Phân tích chuyên sâu mã nguồn và lý do thiết kế','Phụ lục A. Danh mục API','Phụ lục B. Danh mục hàm C++','Phụ lục C. Cấu hình và khắc phục sự cố','Phụ lục D. Mẫu phiếu kiểm thử']:
    p(x)
h('1. Phạm vi và phương pháp khảo sát')
p('ZTAS PoC là hệ thống thử nghiệm kiểm soát đọc và nạp tài liệu theo chính sách. Trọng tâm của PoC là mối liên hệ giữa danh tính, vai trò, đơn vị, nhiệm vụ, thiết bị, vùng mạng, độ nhạy cảm và xác thực bổ sung. Tên gọi Zero Trust thể hiện định hướng kiến trúc, không phải chứng nhận hệ thống đã đáp ứng toàn bộ yêu cầu triển khai trong cơ quan nhà nước.')
p('Tài liệu được lập bằng cách khảo sát các tệp C++, header, Rego, JSON, HTML/JavaScript, CMake/Make, script triển khai và tài liệu README. Trích dẫn nội bộ theo đường dẫn tương đối của source giúp đối chiếu; số dòng có thể thay đổi khi source được cập nhật. Tài liệu không sao chép hash, Device Key, Account Key, mã MFA, private key hay nội dung tài liệu thực tế.')
p('Đánh giá trong tài liệu là đánh giá thiết kế và mã nguồn tại commit nêu trên. Tài liệu không khẳng định năm ca kiểm thử đã PASS, không dựng số liệu hiệu năng và không coi dữ liệu giả lập là kết quả đo trên môi trường triển khai thực tế.')
h('2. Công nghệ và cấu trúc source')
h('2.1. Công nghệ sử dụng',2)
table(['Công nghệ','Chức năng trong source','Giới hạn cần hiểu'],[
('C++17','Dịch vụ HTTP và nghiệp vụ ZTAS','Đây là dịch vụ PoC, không tự tạo bảo đảm an toàn sản phẩm.'),
('cpp-httplib','Đăng ký tuyến HTTP, xử lý yêu cầu và phản hồi','HTTPS phía ngoài do Caddy đảm nhiệm theo quy trình deploy.'),
('nlohmann/json','Phân tích và tạo JSON cho API, cấu hình và log','Cần kiểm soát cấu trúc, quyền truy cập và lưu đồng thời.'),
('OpenSSL','PBKDF2, HMAC, số ngẫu nhiên và so sánh bảo mật','Cần quản lý bí mật, CA và vòng đời khóa trong môi trường thật.'),
('OPA và Rego','Đánh giá chính sách dữ liệu theo yêu cầu','OPA độc lập về quyết định; không tự xác thực đầu vào.'),
('SQLite3','Bảng phân vùng và nội dung tài liệu mô phỏng','Không chứa toàn bộ user, thiết bị hoặc file upload.'),
('HTML/CSS/JavaScript','Giao diện quản trị và đọc tài liệu','Phải tiếp tục kiểm tra quyền ở backend.'),
('Caddy, Docker Compose','Reverse proxy HTTPS nội bộ và chạy OPA','Private CA cần được tin cậy trên client; cấu hình DNS/hosts cần phù hợp.'),
('CMake, Make, vcpkg','Cấu hình, build và triển khai đa nền tảng','Cần compiler, Docker và quyền hệ thống theo README.')])
h('2.2. Cấu trúc thư mục và đường đi khi đọc code',2)
table(['Đường dẫn','Vai trò'],[
('src/main.cpp','Khởi tạo service, đọc biến môi trường, khai báo HTTP endpoint, xử lý tài liệu và ghép các thành phần.'),
('include/ztas/authorization/access_types.hpp','Cấu trúc AccessSubject, ProtectedResource, AccessRequest và AccessDecision.'),
('src/identity/','Xác thực, token, mật khẩu, account key và Step-up.'),
('src/device/','Vòng đời thiết bị, registry, discovery, mã đăng ký và cài đặt bảo mật.'),
('src/policy/ và src/authorization/','Gọi OPA, chuyển đổi request, quyết định lỗi và audit.'),
('src/data/ và src/audit/','SQLite dữ liệu mô phỏng và nhật ký JSONL.'),
('policies/','Quy tắc Rego và dữ liệu role, resource, location, device.'),
('web/','Trang quản trị, đọc tài liệu, kết nối thiết bị và JavaScript/CSS tương ứng.'),
('scripts/, deploy/, Makefile','Thiết lập, build, Caddy HTTPS, gói client và vận hành.'),
('tools/','Kiểm thử kịch bản, cấp thiết bị và công cụ băm.')])
p('Cách lần theo một chức năng: bắt đầu từ nút hoặc fetch trong web/assets/*.js; tìm đường dẫn trong server.Get/Post/Put/Delete của src/main.cpp; tìm lời gọi service; đọc header cho chữ ký hàm, sau đó đọc phần hiện thực .cpp; cuối cùng kiểm tra dữ liệu Rego và kết quả audit. Đây là cách đối chiếu frontend, endpoint, nghiệp vụ và chính sách.')
h('3. Kiến trúc tổng thể và luồng xử lý')
h('3.1. Sơ đồ thành phần',2)
diagram('architecture.png','Hình 3.1. Kiến trúc ZTAS PoC',[(40,130,315,260,'Trình duyệt\nngười dùng / admin','#deebfa'),(390,130,690,260,'Caddy HTTPS\nztas.ptit : cổng chọn','#e8f2df'),(770,130,1110,260,'ZTAS C++\nHTTP loopback :8020','#fff0d2'),(1200,130,1540,260,'OPA\n:8181','#eee4f7'),(390,510,690,650,'JSON tài khoản\nvà thiết bị','#deebfa'),(770,510,1110,650,'SQLite và\ntệp tài liệu','#e8f2df'),(1200,510,1540,650,'Audit JSONL\nvà snapshot','#fff0d2')],[(315,195,390,195),(690,195,770,195),(1110,195,1200,195),(860,260,600,510),(940,260,940,510),(1040,260,1300,510)])
p('Dịch vụ chính lắng nghe HTTP; cấu hình triển khai HTTPS đặt Caddy ở phía trước và thường ràng buộc backend vào 127.0.0.1. OPA được Docker Compose publish về loopback 127.0.0.1:8181. Máy khách không cần gọi OPA trực tiếp để sử dụng ứng dụng; trình duyệt giao tiếp với Caddy và API ZTAS.')
p('Sơ đồ là mô hình logic, không chứng minh firewall, DNS hay chứng chỉ đã được cấu hình đúng. Trên Windows script chọn cổng HTTPS và cập nhật hosts/firewall. Private CA được đưa vào gói cài đặt máy khách; client phải cài tin cậy CA hoặc đã có cơ chế trust tương ứng.')
h('3.2. Các lớp và điểm tin cậy',2)
bullets(['Giao diện: thu thập thao tác, hiển thị kết quả và gọi HTTP; không được coi là nơi quyết định bảo mật duy nhất.','Điểm thực thi: ZTAS kiểm tra phiên, thiết bị, khóa, IP và thực hiện quyết định đối với tài liệu.','Điểm quyết định: OPA nhận input đã chuẩn bị và đối chiếu data.roles, data.devices, data.locations, data.resources.','Kho và log: SQLite, JSON, file tài liệu và JSONL là các nơi lưu riêng biệt; người có quyền máy chủ có thể tiếp cận hệ thống tệp.','Kênh mạng: Caddy mã hóa kết nối bên ngoài. HTTP nội bộ và OPA cần được giới hạn đúng bằng bind/firewall theo cấu hình deploy.'])
h('3.3. Chuỗi xử lý đọc tài liệu',2)
steps(['Người dùng đăng nhập và sử dụng thiết bị đã được cấp phát hoặc khôi phục bằng chứng trình duyệt.','Frontend gửi yêu cầu đọc có phiên hợp lệ và ngữ cảnh thiết bị/vùng mạng tương ứng với API.','handle_document_request kiểm tra khóa thiết bị MFA, trạng thái challenge và tạo AccessRequest.','AccessService::authorize gọi PolicyClient::decide; PolicyClient POST JSON đến /v1/data/zerotrust/authz/decision.','OPA trả PERMIT, DENY hoặc STEP_UP cùng reason_code, rule_id và mức xác thực.','ZTAS thực thi: cấp nội dung khi được phép; tạo challenge khi STEP_UP; trả lỗi khi DENY hoặc OPA không khả dụng; ghi nhật ký.'])
p('Đọc file thực tế và đọc bản ghi tài liệu mẫu là hai đường dữ liệu khác nhau. Với tệp trên đĩa, máy chủ đọc file sau quyết định PERMIT. Với tài liệu mẫu, SecureDataStore::find_document lấy content trong protected_documents. Không nên mô tả mọi file upload đã được lưu thành BLOB trong SQLite.')
h('4. Mô hình dữ liệu và lưu trữ')
h('4.1. Sơ đồ dữ liệu logic',2)
diagram('data.png','Hình 4.1. Các nhóm lưu trữ',[(45,120,395,265,'Tài khoản\ndata/users.json','#deebfa'),(455,120,805,265,'Chính sách thiết bị\npolicies/devices.json','#e8f2df'),(865,120,1215,265,'Device credentials\nJSON hash / runtime','#fff0d2'),(80,490,480,650,'SQLite: data_zones\nprotected_documents','#eee4f7'),(575,490,975,650,'Tệp theo phân vùng\ndata/documents/…','#e8f2df'),(1070,490,1510,650,'Audit\ndata/logs/*.jsonl','#deebfa')],[(395,190,455,190),(805,190,865,190)])
table(['Kho','Dữ liệu','Lưu ý'],[('data/users.json','Tài khoản, role, liên kết thiết bị, unit, task, hash và danh mục đơn vị theo hiện thực.','Không chia sẻ; quyền hệ điều hành và backup phải được quản lý.'),('policies/devices.json','Trạng thái registered, trust, location và thuộc tính thiết bị phục vụ OPA.','Dữ liệu runtime có thể bị Git theo dõi và gây xung đột khi pull.'),('data/device_credentials.json','Thông tin định danh và hash liên quan Device Key.','Không đưa khóa hoặc hash vào báo cáo minh chứng.'),('data/ztas.db','Hai bảng SQLite và dữ liệu tài liệu mẫu.','Sao lưu phù hợp khi DB đang hoạt động; không mặc định mã hóa at rest.'),('data/documents/<zone>/','Tệp được nạp theo năm phân vùng.','Là nội dung file trên hệ thống tệp, không phải BLOB trong DB.'),('data/logs/ và data/saved-logs/','Nhật ký theo ngày JSONL và bản lưu riêng.','Log hoạt động giữ 5 ngày theo mã; snapshot là bản riêng.')])
h('4.2. Schema SQLite',2)
table(['Bảng/cột','Kiểu và ràng buộc','Ý nghĩa'],[('data_zones.zone_id','TEXT PRIMARY KEY','Mã vùng public, internal, confidential, secret, restricted.'),('data_zones.display_name','TEXT NOT NULL','Tên hiển thị.'),('data_zones.sensitivity','TEXT NOT NULL','Nhãn độ nhạy cảm.'),('data_zones.description','TEXT NOT NULL','Mô tả vùng.'),('protected_documents.resource_id','TEXT PRIMARY KEY','Mã tài nguyên, ví dụ internal_document.'),('protected_documents.zone_id','TEXT NOT NULL REFERENCES data_zones','Liên kết đến vùng.'),('protected_documents.title','TEXT NOT NULL','Tên tài liệu mẫu.'),('protected_documents.content','TEXT NOT NULL','Nội dung văn bản mẫu, không phải mọi tệp upload.')])
p('SecureDataStore mở SQLite bằng SQLITE_OPEN_READWRITE, SQLITE_OPEN_CREATE và SQLITE_OPEN_FULLMUTEX; đặt busy timeout 2000 ms, kích hoạt foreign_keys và tạo schema nếu chưa tồn tại. Dữ liệu mẫu dùng INSERT OR IGNORE, vì vậy không nên coi lệnh khởi động là công cụ đồng bộ nội dung đã thay đổi. Truy vấn find_document dùng prepared statement và bind resource_id; list_zones tổng hợp số bản ghi mẫu theo vùng.')
code('SecureDataStore store("data/ztas.db");\nauto item = store.find_document("internal_document");\nif (item) { /* xử lý item->title và item->content */ }')
p('Ví dụ chỉ minh họa cách gọi lớp, không cấp phép truy cập: trong hệ thống thật, bước authorize phải được hoàn thành trước khi đưa nội dung cho người dùng. Xem src/data/secure_data_store.cpp và include/ztas/data/secure_data_store.hpp.')
h('4.3. Sao lưu và phục hồi',2)
steps(['Xác định môi trường lab, dừng hoặc phối hợp với người vận hành để tạo bản sao nhất quán của SQLite, tệp tài liệu và các JSON trạng thái.','Sao lưu data/ztas.db, data/documents, data/users.json, các file cấu hình thiết bị và dữ liệu trạng thái liên quan; lưu riêng log cần minh chứng.','Bảo vệ bản sao bằng quyền truy cập và kênh lưu phù hợp; không commit khóa, mật khẩu, private CA hoặc bản chứa dữ liệu thực.','Thử khôi phục trên bản sao độc lập, xác nhận tài khoản, mapping tài nguyên và file khớp nhau trước khi khẳng định khả năng phục hồi.'])
p('Khi git pull từ chối ghi đè users.json hoặc devices.json, không dùng reset --hard để xử lý vội. Kiểm tra thay đổi và lưu bản sao/stash; xác định bản nào là dữ liệu thực tế cần giữ. Cần cải thiện thiết kế bằng cách tách file mẫu được version control khỏi trạng thái runtime.')
h('5. Xác thực danh tính và token')
h('5.1. Cấu trúc dữ liệu chủ thể',2)
table(['Thuộc tính','Ý nghĩa'],[('username, role','Tên tài khoản và vai trò.'),('auth_level','Mức xác thực hiện tại, không tự đồng nghĩa với quyền role.'),('allowed_device_ids','Thiết bị được gán; dấu * là phạm vi đặc biệt trong dữ liệu PoC.'),('account_expires_at','0 là không có hạn; giá trị dương là Unix epoch.'),('reader_device_id, reader_location_id','Ngữ cảnh phiên đọc gắn với thiết bị và vùng mạng.'),('mfa_challenge_id','Liên kết tới challenge để kiểm tra trạng thái Step-up.'),('organization_unit, assigned_tasks','Đơn vị và các mã phạm vi nhiệm vụ.'),('credential_version','Phiên bản credential để vô hiệu hóa token cũ khi thay đổi liên quan.')])
h('5.2. Hàm chính của AuthService',2)
table(['Hàm','Đầu vào và kết quả','Mối liên hệ'],[('authenticate','username, password → optional<AccessSubject>','Xác thực đăng nhập; không đồng nghĩa đã được đọc tài liệu.'),('authenticate_device_enrollment','username, password, account_key → optional<AccessSubject>','Dùng khi yêu cầu cấp phát thiết bị.'),('create_user','username, role, unit, tasks, mô tả → UserProvisioningResult','Sinh tài khoản và Account Key; quyền tài liệu vẫn do policy.'),('issue_token / issue_reader_token','AccessSubject; phiên đọc nhận thêm device/location','Tạo token có chữ ký với ngữ cảnh phù hợp.'),('verify_token','token → optional<AccessSubject>','Kiểm tra chữ ký, thời hạn và dữ liệu tài khoản/phiên.'),('assign_device / unassign_device','username, device_id → DeviceAssignmentResult','Gắn hoặc gỡ quan hệ tài khoản–thiết bị.'),('update_document_permissions','username, danh sách task, mô tả → kết quả','Giới hạn nhiệm vụ theo vai trò/đơn vị.'),('change_own_password / reset_user_password_to_default','Dữ liệu mật khẩu hoặc username → kết quả','Đổi mật khẩu cá nhân và reset mặc định bởi admin.')])
p('Trong auth_service.cpp, mật khẩu được băm PBKDF2-HMAC-SHA256 với salt ngẫu nhiên 16 byte, 200.000 vòng khi tạo và giá trị dẫn xuất 32 byte. Khi kiểm tra, code phân tích định dạng, yêu cầu số vòng tối thiểu và dùng CRYPTO_memcmp để so sánh. APP_TOKEN_SECRET phải có ít nhất 32 ký tự khi khởi động; không ghi giá trị secret vào tài liệu hoặc nhật ký.')
p('Account Key dùng trong luồng gửi yêu cầu cấp thiết bị mới, không phải chính sách đọc tài liệu và cũng không phải Device Key. Device Key và browser proof có vai trò riêng trong xác định ngữ cảnh thiết bị. Cần chuyển các thông tin cấp phát qua kênh phù hợp; không diễn giải việc có một trong các khóa là tự động có quyền đọc.')
h('5.3. Ví dụ đọc chữ ký hàm và giá trị trả về',2)
code('auto user = auth_service.authenticate(username, password);\nif (!user.has_value()) { /* từ chối xác thực */ }\n// user->role, user->organization_unit và các thuộc tính khác\n// tiếp tục được đánh giá ở bước authorize.')
p('std::optional thể hiện khả năng không có đối tượng hợp lệ. Luôn kiểm tra has_value trước khi dùng toán tử ->. Username và password trong ví dụ phải lấy từ đầu vào đã được bảo vệ; không hard-code hoặc ghi vào log. Đây là ví dụ minh họa API nội bộ C++, không phải endpoint để gửi password qua HTTP thuần từ máy khác.')
h('5.4. Quy ước đặt tên và quản lý biến',2)
p('Source dùng tên kiểu PascalCase như AuthService, AccessRequest và SecureDataStore; tên hàm, biến cục bộ và trường dữ liệu thường dùng snake_case như verify_token, source_ip và organization_unit. Hằng số dùng tiền tố k như kPublicDocument và kDocumentZones. Biến thành viên private thường kết thúc bằng dấu gạch dưới, ví dụ users_file_, mutex_ hoặc token_secret_. Đây là quy ước quan sát từ code, không phải cơ chế bảo mật hay quy tắc bắt buộc của C++.')
p('Khi thêm biến, chọn tên thể hiện nguồn và ý nghĩa: observed_source_ip là IP do server quan sát; requested_location_id là vùng được gửi trong yêu cầu; device_key_verified là kết quả xác thực chứ không phải khóa. Không đặt mật khẩu hoặc token vào biến toàn cục không cần thiết, không ghi chúng ra log, và không xem giá trị do trình duyệt tự khai là thông tin đã được xác thực.')
code('// Quy ước minh họa\nconst std::string resource_id = "internal_document";\nconst int minimum_trust = 2;\nconst auto decision = access_service.authorize(request);\nif (decision.policy_available && decision.is_permitted()) {\n    // Chỉ trả nội dung sau khi đã kiểm tra đủ điều kiện.\n}')
p('Các tên username, role, organization_unit, assigned_tasks và device_id xuất hiện ở cả C++ lẫn JSON; đổi tên một phía mà không thay đổi phía còn lại có thể khiến OPA nhận thiếu dữ liệu. Khi thay schema, tìm toàn bộ nơi tạo request, nhận API, đọc cấu hình, ghi log và hiển thị giao diện; tạo fixture kiểm thử trước khi đưa thay đổi vào hệ thống.')
h('5.5. Cách lần theo và mở rộng một chức năng',2)
steps(['Xác định thao tác: ví dụ chọn tài liệu cấp 3 trong web/assets/documents.js. Tìm fetch và endpoint được gọi; không ghi token thật vào tài liệu.','Tìm route tương ứng trong src/main.cpp; đọc cách lấy subject, kiểm tra headers, chọn ProtectedResource và phản hồi HTTP.','Đọc AccessService::authorize và PolicyClient::decide để biết payload gửi OPA và hành vi khi không kết nối được.','Mở policies/authz.rego, roles.json và resources.json để xác định rule và ngưỡng thực sự.','Nếu bổ sung thuộc tính, cập nhật kiểu C++, payload, policy, nơi cấp dữ liệu và kiểm thử cả trường hợp thiếu/sai thuộc tính.'])
p('Mọi ví dụ là cách tiếp cận kiểm thử trong môi trường mô phỏng. Việc gọi trực tiếp một hàm lưu trữ hoặc đặt sẵn cờ verified=true trong test không thay cho luồng xác thực và liên kết thiết bị của ứng dụng.')
h('6. Thiết bị và vòng đời cấp phát')
h('6.1. Các trạng thái và thành phần',2)
p('DeviceDiscoveryService ghi nhận yêu cầu hoặc thiết bị chờ duyệt. DeviceManagementService thực hiện enroll, revoke, block, remove, cập nhật IP và security context. DeviceRegistry kiểm tra định danh, trạng thái và IP. EnrollmentCodeService hỗ trợ luồng mã đăng ký; luồng browser có Account Key và cơ chế khôi phục bằng chứng thiết bị cũ.')
steps(['Quản trị tạo tài khoản và chuyển Account Key qua kênh phù hợp.','Máy khách cài tin cậy CA/cấu hình tên máy chủ theo gói, mở trang kết nối và gửi thông tin tài khoản cùng Account Key.','Yêu cầu được ghi vào hàng chờ; quản trị xem thông tin mô phỏng và chọn phê duyệt.','Khi cấp phát, service tạo hoặc cập nhật dữ liệu thiết bị, định danh, liên kết tài khoản và policy.','Policy thiết bị được đồng bộ; client hoàn tất ngữ cảnh phiên. Truy cập tài liệu tiếp tục phải qua policy.'])
p('Việc tạo đơn vị trong trang Tài khoản và gán đơn vị cho thiết bị hiện hỗ trợ quản lý, không đồng nghĩa policy đã thực thi phân vùng thiết bị theo đơn vị. Bản policy tài liệu cấp 2–5 hiện gắn unit-a; chưa hình thành kho riêng có đầy đủ chính sách độc lập cho tất cả đơn vị.')
h('6.2. Các hàm quản trị thiết bị',2)
table(['Hàm','Tác dụng và điều kiện'],[('enroll','Cấp phát device_id, trust, location, assigned_username và ngữ cảnh; trả DeviceOperationResult.'),('revoke','Thu hồi trạng thái truy cập của thiết bị.'),('block','Đánh dấu BLOCKED và vô hiệu hóa thông tin định danh theo luồng hiện thực.'),('update_allowed_ip','Thay IP được phép cho thiết bị, không tự sinh Device Key mới.'),('update_security_context','Cập nhật trust 1–5 và location đã có; không tự nâng role người dùng.'),('reissue_device_key','Cấp lại khóa thiết bị đang hoạt động.'),('recover_browser_proof','Khôi phục proof cho thiết bị đang hoạt động sau kiểm tra ràng buộc.'),('remove','Xóa thiết bị và liên kết liên quan theo mã; log audit được giữ.')])
p('IP của client phải lấy từ kết nối đáng tin cậy. Code có cơ chế tin thông tin chuyển tiếp từ proxy loopback theo cấu hình; cần triển khai proxy và firewall đúng để tránh client tự giả mạo. Trong môi trường NAT hoặc máy ảo, địa chỉ quan sát được có thể là địa chỉ gateway/host; không khẳng định đó luôn là IP riêng thực của máy khách.')
h('7. Mô hình quyết định và chính sách Rego')
h('7.1. Tổ hợp AccessRequest',2)
code('AccessRequest request{subject, device_id, location_id,\n    device_key_verified, source_ip, source_ip_verified, resource, "read"};\nAccessDecision decision = access_service.authorize(request);\nif (decision.is_permitted()) { /* trả tài nguyên */ }')
p('AccessRequest gồm AccessSubject, định danh thiết bị, location, hai cờ đã kiểm tra khóa/IP, IP quan sát được, ProtectedResource và action. AccessDecision có policy_available, effect, rule_id, reason_code, severity, policy_version, current_auth_level, required_auth_level và resource_id. Hàm is_permitted chỉ đúng khi policy có sẵn và effect là PERMIT.')
p('PolicyClient::decide chuyển AccessRequest thành JSON và gọi OPA. Các cờ key_verified và ip_verified là thông tin do ZTAS chuẩn bị; OPA không tự cầm Device Key, tự xác thực mật khẩu hoặc tự kiểm tra địa chỉ TCP. Vì vậy, kiểm thử trực tiếp OPA không chứng minh lớp xác minh trước OPA an toàn.')
h('7.2. Bảng tài nguyên và ngưỡng',2)
diagram('decision.png','Hình 7.1. Luồng đánh giá truy cập',[(45,320,310,460,'Yêu cầu đọc\nvà ngữ cảnh','#deebfa'),(390,320,680,460,'ZTAS xác thực\nvà tạo input','#e8f2df'),(760,320,1050,460,'OPA đánh giá\nchính sách','#eee4f7'),(1210,80,1525,190,'PERMIT','#e1f4e6'),(1210,340,1525,450,'DENY','#fce3e3'),(1210,600,1525,710,'STEP_UP','#fff0ce')],[(310,390,390,390),(680,390,760,390),(1050,350,1210,135),(1050,390,1210,395),(1050,430,1210,655)])
table(['Cấp / ID','Đơn vị / nhiệm vụ','Trust / mạng / xác thực tối thiểu'],[('1 public_document','shared / public','1 / 0 / 1'),('2 internal_document','unit-a / internal-a','2 / 1 / 1'),('3 confidential_document','unit-a / sensitive-a','3 / 1 / 2'),('4 secret_document','unit-a / secret-a','4 / 2 / 3'),('5 restricted_document','unit-a / restricted-a','5 / 3 / 5')])
p('Giá trị trong bảng lấy từ policies/resources.json, không phải kết quả đo thực tế. role_sufficient so sánh cấp tài nguyên với mảng document_levels tại roles.json. Do đó admin kỹ thuật có role level 5 trong dữ liệu nhưng document_levels chỉ [1,2]; business_admin có [1,2,3,4,5], vẫn chịu các điều kiện khác. Trường min_role_level trong resources là dữ liệu mô tả; cần đối chiếu hàm role_sufficient khi giải thích cách thực thi.')
h('7.3. Phân loại vùng mạng',2)
table(['Vùng','Mức','Ý nghĩa'],[('external-network','0','Bên ngoài.'),('vpn-network','1','Mạng VPN mô phỏng.'),('lab-network','2','Mạng lab mô phỏng.'),('campus-network','3','Mạng nội bộ cơ quan mô phỏng.'),('secure-zone','4','Vùng an toàn cao hơn.')])
p('Mức vùng mạng chỉ là một thuộc tính trong chính sách, không chứng minh mạng thực được cách ly hoặc được bảo vệ theo mức tương ứng. Vùng nội bộ không tự bảo đảm quyền đọc cấp cao nếu role, nhiệm vụ, trust hoặc xác thực chưa đủ.')
h('7.4. Quy trình và mã từ chối',2)
p('Policy mặc định DENY. Các điều kiện chính gồm tài nguyên, role, location và thiết bị tồn tại; thiết bị đã đăng ký, không bị khóa; khóa/IP được xác nhận; tài khoản còn hạn; liên kết tài khoản–thiết bị phù hợp; location khớp thiết bị; role, unit và nhiệm vụ phù hợp; trust và location đủ; cuối cùng mức xác thực đủ. STEP_UP được dùng khi các điều kiện trước đạt nhưng auth_level chưa đủ.')
table(['Mã lý do','Ý nghĩa'],[('DEVICE_NOT_REGISTERED / DEVICE_REGISTRATION_INACTIVE','Thiết bị không có trong policy / chưa được kích hoạt.'),('DEVICE_KEY_INVALID / DEVICE_IP_NOT_ALLOWED','Không xác thực được khóa hoặc IP không đạt.'),('ACCOUNT_DEVICE_BINDING_FAILED','Tài khoản chưa gắn thiết bị.'),('ROLE_LEVEL_INSUFFICIENT','Role không được phép cấp tài liệu.'),('ORGANIZATION_UNIT_NOT_ALLOWED','Đơn vị không phù hợp.'),('TASK_SCOPE_NOT_ASSIGNED','Thiếu nhiệm vụ/phạm vi.'),('DEVICE_TRUST_INSUFFICIENT','Độ tin cậy thiết bị chưa đạt.'),('LOCATION_LEVEL_INSUFFICIENT','Mức mạng chưa đạt.'),('AUTH_LEVEL_INSUFFICIENT','Cần Step-up.'),('OPA_UNAVAILABLE','ZTAS không nhận được quyết định OPA; áp dụng từ chối an toàn.')])
h('8. Xác thực bổ sung Step-up')
h('8.1. Mô hình hoạt động',2)
p('MfaService quản lý challenge do admin cấp mã cho yêu cầu trong lab. issue_challenge giới hạn mức đích từ 2 đến 5 và tạo thời hạn 900 giây. Code tìm challenge đã tồn tại theo username để tránh gửi lặp trong vòng đời của challenge. Chú thích gọi đây là một yêu cầu theo phiên, nhưng hiện thực tìm theo username; cần kiểm thử các phiên đồng thời và các mức tài liệu khác nhau trước khi mô tả là cơ chế phân biệt từng phiên.')
p('issue_admin_code kiểm tra mã tối thiểu 6 ký tự, ít nhất một chữ hoa và một ký tự đặc biệt; lưu fingerprint thay vì mã rõ. Đây là mã do quản trị cấp thủ công trong mô hình, không nên đồng nhất với TOTP, FIDO2 hoặc hệ thống xác thực chống giả mạo chuyên dụng. Việc có thực sự đạt nhiều yếu tố độc lập còn tùy cách chuyển mã và quản lý kênh.')
h('8.2. Sai mã, khóa và khôi phục',2)
steps(['Người dùng chọn tài liệu yêu cầu mức xác thực cao; OPA trả STEP_UP và hệ thống tạo hoặc trả challenge.','Admin xem yêu cầu và cấp mã phù hợp.','Người dùng nhập mã; verify_challenge kiểm tra trạng thái, chủ thể, thời hạn và fingerprint.','Khi sai, bộ đếm tăng; từ lần sai thứ ba, thiết bị bị khóa và các challenge tương ứng bị thu hồi theo mã.','Admin gỡ khóa; các challenge cũ bị xóa để yêu cầu một challenge mới.'])
p('Danh sách challenge được giữ trong bộ nhớ của process; trạng thái khóa thiết bị được tải/lưu qua tệp cấu hình. Khởi động lại hoặc chạy nhiều instance cần được kiểm thử, vì không thể mặc định coi challenge là trạng thái dùng chung bền vững. Việc audit và đồng bộ đồng thời cũng cần được đánh giá trong môi trường thật.')
h('9. Quản lý tài liệu và API')
h('9.1. Đọc, liệt kê và nạp',2)
p('Năm thư mục file tương ứng public, internal, confidential, secret, restricted. Khi chọn vùng, frontend gọi endpoint liên quan đến danh sách file; khi mở file, ZTAS kiểm tra ngữ cảnh và policy trước khi đọc file. Mã giới hạn tệp 25 MiB trong đường xử lý đọc và upload; safe_document_name giới hạn tên, yêu cầu chỉ là tên file và không bắt đầu bằng dấu chấm.')
p('Upload dùng multipart/form-data. write_stored_file ghi tạm đuôi .uploading rồi rename; nếu rename thất bại có nhánh xóa file đích và thử lại. Trường hợp trùng tên có thể thay thế nội dung hiện có: người vận hành cần kiểm tra hành vi này trên bản sao và có sao lưu phù hợp. Đây là lưu trữ hệ thống tệp, không phải cơ sở dữ liệu phiên bản tài liệu.')
h('9.2. Mối liên hệ giao diện — backend',2)
p('Các trang dashboard.html, accounts.html, documents.html, logs.html, connect-device.html có JavaScript tương ứng trong web/assets. JavaScript dùng fetch tới các đường /api; main.cpp đăng ký handler và gọi service. Chỉ ẩn nút hoặc vùng trên frontend không chứng minh API được bảo vệ: cần kiểm thử trực tiếp endpoint với tài khoản không đủ quyền.')
h('10. Triển khai và vận hành')
h('10.1. Các điều kiện chuẩn bị',2)
p('Theo README hiện tại, môi trường Windows cần Git, CMake 4.4.4+, MSYS2 MinGW-w64 x64 và Docker Desktop; Caddy được script tải nếu chưa có. macOS cần Xcode Command Line Tools, Homebrew, CMake, Caddy, Docker và các công cụ nêu trong README. Máy chủ Ubuntu/Debian sử dụng Docker Engine/Compose, Caddy và toolchain tương ứng.')
p('Quá trình tải dependency hoặc Caddy yêu cầu mạng và có thể thất bại do proxy, DNS hoặc quyền truy cập. Cần kiểm tra nguồn tải, cấu hình máy và phiên bản thực tế; không nên mô tả tự động tải như bảo đảm mọi máy đều build thành công.')
h('10.2. Server Windows',2)
code('cd /d E:\\ZTAS_PoC\nset VCPKG_FORCE_SYSTEM_BINARIES=\nmingw32-make deploy')
p('Chạy CMD với quyền quản trị theo README. Tác vụ deploy có thể cập nhật hosts, firewall, tạo CA cục bộ, khởi động process và tạo gói client; phải hiểu tác động trước khi chạy. Script có bước chọn cổng HTTPS hoặc dùng ZTAS_HTTPS_PORT. Cổng 8443 trong ví dụ là cổng minh họa, không được giả định là cổng đã chọn trong mọi lần chạy.')
code('curl.exe --ssl-no-revoke https://ztas.ptit:8443/health\nmingw32-make logs')
p('Nếu chọn cổng khác, thay 8443 bằng cổng được in khi deploy. --ssl-no-revoke là tùy chọn kiểm tra trên Windows khi CA nội bộ không có dịch vụ thu hồi phù hợp; không phải bằng chứng chuỗi chứng chỉ hoặc hạ tầng thu hồi được triển khai đầy đủ.')
h('10.3. Server macOS và Linux',2)
code('make deploy-https ZTAS_SERVER_IP=192.168.2.10\ncurl --fail https://ztas.ptit:8443/health')
p('Địa chỉ 192.168.2.10 chỉ là ví dụ; dùng IPv4 thực tế của server. Cần xem docs/BUILD-ALL-PLATFORMS.md và README theo phiên bản đang chạy. Thao tác cấu hình hosts, firewall và trust CA có thể yêu cầu sudo hoặc quyền quản trị. Nếu mạng, cổng hoặc CA thay đổi, kiểm tra lại kết nối và cập nhật gói client theo quy trình.')
h('10.4. Máy khách và giới hạn CA',2)
p('Gói Client_PoC chứa launcher theo hệ điều hành và các tệp hỗ trợ như CA/cấu hình. Theo README phải chuyển cả gói, không chỉ một launcher. Windows có thể yêu cầu UAC; macOS và Ubuntu yêu cầu quyền phù hợp để sửa trust store/hosts. Firefox trên Ubuntu có thể dùng kho chứng chỉ riêng và cần cấu hình CA theo hướng dẫn của README.')
p('Tên miền ztas.ptit dùng cho lab và không phải bằng chứng tên miền công cộng hoặc chứng thư được trình duyệt tin cậy sẵn. Private CA chỉ bảo vệ tính xác thực kết nối khi CA được chuyển và cài tin cậy an toàn; không phát tán private key. Thay đổi IP cần cơ chế định tuyến/tên phù hợp; không thể khẳng định mọi mạng tự phát hiện server chỉ dựa trên một file hosts cũ.')
h('10.5. Cấu hình và lệnh vận hành',2)
table(['Biến hoặc lệnh','Mặc định / công dụng'],[('APP_TOKEN_SECRET','Bắt buộc tối thiểu 32 ký tự; bí mật ký token, không ghi vào báo cáo.'),('OPA_HOST','127.0.0.1; PolicyClient dùng cổng 8181.'),('ZTAS_BIND_ADDRESS','Mặc định code 0.0.0.0; deployment HTTPS đặt loopback theo script.'),('ZTAS_SECURE_COOKIES','Bật Secure cookie khi triển khai HTTPS.'),('ZTAS_TRUST_LOOPBACK_PROXY','Điều khiển tin header proxy loopback; phải kết hợp cấu hình mạng thực tế.'),('ZTAS_LOCATOR_PORT','UDP 8021 theo mặc định code.'),('DATA_STORE_FILE','data/ztas.db.'),('DOCUMENT_STORAGE_DIRECTORY','data/documents.'),('mingw32-make build / make build','Biên dịch; không đồng nghĩa đã khởi động server.'),('mingw32-make deploy / make deploy-https','Triển khai theo script và điều kiện quyền/mạng.'),('make scenario-test','Build và chạy công cụ kiểm thử OPA theo Makefile; có tác động khởi động OPA.')])
h('11. Thiết kế và thực hiện kiểm thử')
h('11.1. Nguyên tắc kiểm thử và chuẩn bị',2)
p('Mọi tài khoản, thiết bị và tài liệu phục vụ kiểm thử phải là mô phỏng. Trước khi thực hiện, ghi nhận commit, hệ điều hành server/client, phiên bản OPA, cấu hình role, trust, location, đơn vị, task, cổng HTTPS và trạng thái hệ thống. Không đưa password, Account Key, Device Key hoặc private CA vào ảnh chụp minh chứng.')
p('Phân biệt ba mức: kiểm thử rule OPA bằng input giả lập; kiểm thử API ZTAS với các điều kiện thực của phiên; kiểm thử đầu cuối từ giao diện. PASS ở mức OPA không chứng minh các chức năng xác thực, IP, trình duyệt, MFA hay đường truyền đều hoạt động. Mỗi mức cần minh chứng riêng.')
table(['Ca','Đầu vào chính','Dự kiến theo đề cương'],[('TC-01','employee A; thiết bị trusted; tài liệu nội bộ A; đúng nhiệm vụ','PERMIT'),('TC-02','employee B; thiết bị trusted; tài liệu nội bộ A','DENY vì đơn vị/nhiệm vụ'),('TC-03','employee A; thiết bị untrusted/chưa đăng ký','DENY hoặc đánh giá bổ sung; không đọc khi chưa đủ điều kiện'),('TC-04','manager A; thiết bị trusted; tài liệu nhạy cảm A','STEP_UP khi thiếu xác thực, PERMIT sau khi đủ điều kiện'),('TC-05','admin kỹ thuật; thiết bị trusted; tài liệu hạn chế','DENY do quyền kỹ thuật không mặc định có quyền đọc')])
h('11.2. TC-01 — Chuyên viên A được phép đọc',2)
p('Mục tiêu: xác nhận một yêu cầu hợp lệ được cho phép khi đầy đủ điều kiện. Chuẩn bị tài khoản employee thuộc unit-a, task internal-a, thiết bị đã được duyệt và gắn đúng tài khoản, trust tối thiểu 2, location tối thiểu 1, IP hợp lệ và tài liệu mẫu ở vùng internal.')
steps(['Đăng nhập bằng tài khoản thử nghiệm trên thiết bị đã cấp.','Mở menu Tài liệu, chọn vùng Nội bộ và chọn tài liệu mô phỏng.','Quan sát danh sách và việc mở nội dung; kiểm tra nhật ký AUTHZ_DECISION.','Ghi nhận effect, reason_code, rule_id, thời gian, tài khoản và thiết bị.'])
p('Dự kiến: PERMIT / ACCESS_GRANTED khi tất cả điều kiện khác cũng đạt. Nếu nhận DENY cần đọc reason_code thay vì kết luận ngay policy sai; ghi lại cấu hình thực tế. Bằng chứng: ảnh cấu hình quyền, ảnh kết quả và bản ghi tương ứng đã che thông tin nhạy cảm.')
h('11.3. TC-02 — Chuyên viên B ngoài phạm vi',2)
p('Mục tiêu: kiểm tra tính độc lập giữa role và phạm vi đơn vị/nhiệm vụ. Chuẩn bị employee unit-b, thiết bị trusted đáp ứng điều kiện và tài nguyên internal_document thuộc unit-a. Kiểm thử trong giao diện có thể không hiển thị vùng không được phép; cần bổ sung quan sát API theo cách được ủy quyền và xem audit, không thay đổi bảo vệ frontend để truy cập nội dung.')
steps(['Đăng nhập tài khoản B tại thiết bị hợp lệ.','Yêu cầu tài nguyên nội bộ A theo kịch bản mô phỏng.','Đối chiếu kết quả: DENY, không có nội dung; kiểm tra ORGANIZATION_UNIT_NOT_ALLOWED nếu những điều kiện được đánh giá trước đó đều đạt.','Lưu bằng chứng và mô tả lý do hiển thị theo thực tế.'])
p('Tool OPA tạo subject có task internal-a để cô lập điều kiện unit; điều này là dữ liệu giả lập gửi thẳng tới OPA, không chứng minh giao diện tạo tài khoản B cho phép gán task đó.')
h('11.4. TC-03 — Thiết bị không tin cậy',2)
p('Mục tiêu: kiểm tra hệ thống không cấp nội dung khi thiết bị chưa đăng ký hoặc không đạt điều kiện. Có hai biến thể cần phân biệt: device_id không tồn tại trong policy và device đã tồn tại nhưng registered=false. Các biến thể có thể trả reason_code khác nhau.')
steps(['Chọn thiết bị thử nghiệm chưa được duyệt hoặc cấu hình untrusted trên môi trường cô lập.','Dùng tài khoản A hợp lệ gửi yêu cầu đến tài liệu nội bộ A.','Xác nhận không nhận nội dung; kiểm tra DEVICE_NOT_REGISTERED hoặc DEVICE_REGISTRATION_INACTIVE theo dữ liệu thực tế.','Đối chiếu log và không kết luận từ chối đúng nếu thực ra OPA không kết nối.'])
p('Lưu ý từ source: tools/ztas_scenario_test.cpp dùng device_id guest-laptop-01 và kỳ vọng DEVICE_REGISTRATION_INACTIVE. Nếu ID này hoàn toàn không có trong data.devices, Rego trả DEVICE_NOT_REGISTERED trước; ca sẽ FAIL về reason dù effect vẫn là DENY. Muốn kiểm tra chính xác reason phải chuẩn bị fixture tương ứng hoặc sửa kỳ vọng theo mục tiêu kiểm thử.')
h('11.5. TC-04 — Quản lý A và Step-up',2)
p('Mục tiêu: kiểm tra điều kiện xác thực bổ sung đối với tài liệu confidential_document cấp 3. Chuẩn bị manager unit-a, task sensitive-a, trust tối thiểu 3, location tối thiểu 1 và tài khoản/thiết bị được liên kết hợp lệ.')
steps(['Bắt đầu ở auth_level 1, chọn tài liệu cấp 3. Dự kiến OPA trả STEP_UP và hệ thống hiển thị yêu cầu mã.','Admin cấp mã cho challenge trong giao diện quản trị.','Người dùng nhập mã; xác nhận hệ thống đánh giá lại và cho đọc nếu mọi điều kiện vẫn hợp lệ.','Chụp bằng chứng không lộ mã và đối chiếu audit.'])
p('Tool C++ trong source đặt auth_level=2 và kiểm tra PERMIT sau Step-up ở mức input giả lập; nó không thực hiện việc admin cấp mã hay người dùng nhập mã. Do đó cần kiểm thử riêng phần trước và sau Step-up trên giao diện/API.')
h('11.6. TC-05 — Admin kỹ thuật không mặc định đọc dữ liệu mật',2)
p('Mục tiêu: kiểm tra phân tách nhiệm vụ. Dùng role admin kỹ thuật và thiết bị trusted, truy cập restricted_document. Theo roles.json, document_levels của admin là [1,2], còn restricted_document thuộc cấp 5.')
steps(['Đăng nhập tài khoản admin kỹ thuật và xác định quyền quản trị đang có.','Thực hiện yêu cầu đọc tài liệu cấp 5 theo phương pháp kiểm thử được phép.','Xác nhận DENY / ROLE_LEVEL_INSUFFICIENT nếu những điều kiện trước trong policy đã đạt.','Đối chiếu log; xác nhận nội dung không được trả về.'])
p('Trường hợp giao diện ẩn tài nguyên không đủ để kết luận endpoint an toàn. Cần ghi rõ phương thức kiểm tra backend. Việc admin có quyền truy cập hệ điều hành hoặc file server là phạm vi khác, không được chứng minh an toàn chỉ bằng kết quả API DENY.')
h('11.7. Công cụ kiểm thử có trong source',2)
code('mingw32-make scenario-test\nrem macOS/Linux: make scenario-test')
p('Target build và khởi động OPA theo Makefile, sau đó chạy ztas_scenario_test. File tools/ztas_scenario_test.cpp tạo 5 AccessRequest và gọi PolicyClient trực tiếp. Báo cáo dự kiến tại runtime/test-reports/scenario-report.json. Tool so sánh cả effect và reason_code; decision rỗng được xem là không đạt, không thể hiểu là DENY thành công.')
p('Công cụ độc lập E:\\ZTAS-Automation-Test là tiện ích bên ngoài repo được tạo trong phiên làm việc trước, có kich-ban.json và kiem-thu.ps1. Cần xác nhận lại sự tồn tại, tính tương thích và đầu vào của công cụ này với source/OPA hiện tại trước khi sử dụng làm bằng chứng. Không coi kết quả tool là đã chạy nếu chưa có báo cáo thực tế.')
h('12. Kiểm thử mở rộng')
table(['Trường hợp','Thao tác / điều kiện','Kết quả cần kiểm tra'],[('Tài khoản không gắn thiết bị','Dùng thiết bị hợp lệ nhưng không có trong allowed_device_ids','Từ chối và audit; không trả nội dung.'),('Device Key sai','Sai hoặc thiếu khóa ở luồng yêu cầu sử dụng Device Key','Từ chối; kiểm tra đúng mã lỗi.'),('Trust thấp','Hạ trust dưới min_device_trust của tài nguyên','DENY với lý do tương ứng nếu các điều kiện trước đã đạt.'),('Vùng mạng thấp','Chọn location dưới min_location_level','DENY; xác nhận location khớp cấu hình thiết bị.'),('MFA sai ba lần','Tạo challenge hợp lệ và nhập sai ba lần','Khóa thiết bị theo mã; các lần tiếp theo không đọc được.'),('Gỡ khóa MFA','Admin gỡ khóa và tạo challenge mới','Mã cũ không dùng lại; challenge mới cần được cấp.'),('Thu hồi mã','Admin thu hồi challenge đã cấp','Phiên/challenge không còn hợp lệ theo bước kiểm tra.'),('Xóa tài khoản','Xóa tài khoản thử nghiệm và kiểm tra phiên','Không cho truy cập tiếp; kiểm tra thời điểm phát hiện.'),('OPA không khả dụng','Ngắt OPA trong môi trường thử nghiệm cô lập','ZTAS fail closed, ghi OPA_UNAVAILABLE; không trả tài liệu.'),('Truy cập trực tiếp URL','Yêu cầu endpoint không qua nút giao diện','Backend vẫn xác thực và phân quyền.'),('Tệp không hợp lệ','Tên đường dẫn bất thường hoặc file vượt giới hạn','Từ chối, không đọc/ghi ngoài thư mục cho phép.'),('Khởi động lại server','Tạo challenge rồi restart trong lab','Kiểm tra mất trạng thái challenge trong bộ nhớ và phục hồi lock.')])
p('Mỗi phép thử có thay đổi trạng thái phải thực hiện trên bản dữ liệu lab, có kế hoạch khôi phục. Khi chụp màn hình, che thông tin bí mật; giữ timestamp, rule_id và reason_code để liên hệ với bảng kết quả. Nếu các điều kiện cùng sai, lý do nhận được có thể không phải điều kiện đang muốn cô lập; phải kiểm soát các thuộc tính còn lại.')
h('13. Đánh giá và thiếu sót')
h('13.1. Giá trị của mô hình',2)
p('Thiết kế tách phần quyết định chính sách khỏi phần ứng dụng và kết hợp nhiều thuộc tính thay vì chỉ kiểm tra role. Quyền admin kỹ thuật tách khỏi quyền đọc cấp cao; Step-up và log giúp minh họa thêm xác thực theo ngữ cảnh và truy vết. Cấu trúc này phù hợp cho bài toán minh họa PBAC/Zero Trust với dữ liệu mô phỏng.')
p('Các nhận định trên mô tả năng lực theo mã, không khẳng định hệ thống đã được kiểm thử an ninh toàn diện hay đạt độ trưởng thành Zero Trust cụ thể. Để kết luận ca nào đạt phải có kết quả thực nghiệm được lưu; bản tài liệu không tự tạo hay suy diễn kết quả.')
h('13.2. Các giới hạn chính',2)
bullets(['Phân vùng tài liệu cấp 2–5 đang gắn unit-a và ID tài nguyên cố định; chưa có phân vùng tài liệu độc lập đầy đủ cho mọi đơn vị.','Đơn vị của thiết bị hiện là thông tin quản lý; chưa được khẳng định là một điều kiện độc lập trong Rego.','Cơ chế tin cậy thiết bị, IP, browser proof và quản lý trạng thái cần thử nghiệm trước các trường hợp sao chép token, NAT, khôi phục, đồng thời và thu hồi.','Step-up do admin đặt mã thủ công; chưa chứng minh các yếu tố độc lập hay chống phishing, không tương đương TOTP/FIDO2. Challenge nằm trong bộ nhớ process.','Dữ liệu phân tán giữa JSON, SQLite, thư mục file và log; không có giao dịch chung đảm bảo cập nhật đồng bộ toàn bộ kho khi có lỗi hoặc nhiều tiến trình.','Một số file runtime được Git theo dõi, dễ gây xung đột pull; cần tách dữ liệu mẫu và dữ liệu vận hành.','Lưu trữ tệp/SQLite chưa mặc định được chứng minh mã hóa at rest hoặc có versioning và sao lưu/khôi phục đã kiểm thử.','Private CA yêu cầu phân phối tin cậy; tên nội bộ, IP thay đổi, NAT và proxy cần quản lý đúng.','Audit mặc định lưu 5 ngày và ghi ra file; chưa có bằng chứng chống sửa log, SIEM hoặc quy trình lưu trữ dài hạn.','Chưa có kết quả định lượng thời gian phản hồi, tải đồng thời hay so sánh thực nghiệm với RBAC; không tự đưa con số.','Chưa thể khẳng định tuân thủ pháp luật hoặc phù hợp xử lý bí mật nhà nước thực tế chỉ từ việc mô phỏng 5 cấp dữ liệu.'])
h('13.3. Các rủi ro cần kiểm chứng kỹ',2)
p('Ưu tiên kiểm thử các quy tắc có thể cùng khớp trong policies/authz.rego: ví dụ thiết bị BLOCKED đồng thời thiếu hoặc sai Device Key. OPA có thể báo xung đột nếu nhiều giá trị decision khác nhau cùng được suy diễn; phải tái hiện bằng fixture cô lập trước khi kết luận. Kiểm thử cần xác nhận backend fail closed khi OPA trả lỗi.')
p('Kiểm tra đường managed_reader_session trong handle_document_request: cờ key/IP có thể được chấp nhận dựa trên ngữ cảnh reader session đã gắn. Đây là thiết kế cần phân tích toàn bộ luồng cấp token, thu hồi và cập nhật IP khi đánh giá liên tục; không được suy ra từ tên biến rằng Device Key/IP luôn được kiểm tra độc lập mỗi lần đọc.')
p('Kiểm tra xung đột dữ liệu khi DeviceManagementService và AuthService cùng ghi users.json bởi các mutex theo đối tượng dịch vụ có thể không phải một khóa liên tiến trình/chung. Đây là nguy cơ cần kiểm thử đồng thời và rà soát toàn bộ các đường ghi trước khi kết luận có lỗi cụ thể.')
h('13.4. So sánh khái quát RBAC',2)
table(['Tiêu chí','RBAC cơ bản','ZTAS PoC'],[('Đầu vào','Vai trò và phân quyền cho vai trò','Role cộng unit, task, thiết bị, location, auth và tài nguyên.'),('Ưu điểm','Dễ hiểu và triển khai với ít role','Mô tả điều kiện nghiệp vụ và ngữ cảnh chi tiết hơn.'),('Chi phí','Khó biểu diễn điều kiện biến thiên nếu chỉ có role','Tăng chi phí quản lý thuộc tính, policy và kiểm thử kết hợp.'),('Minh chứng','Cần bộ kịch bản chuẩn','Cần chạy trên cùng fixture để so sánh thực nghiệm.')])
h('14. Đề xuất hoàn thiện')
steps(['Hoàn tất kiểm thử 5 kịch bản, kiểm tra các điều kiện dữ liệu và lưu minh chứng thực tế.','Tách đơn vị và tài nguyên theo đơn vị trong mô hình dữ liệu, policy và giao diện; bảo đảm các endpoint liệt kê/đọc/upload dùng cùng nguồn sự thật.','Bổ sung kiểm thử tự động ở nhiều tầng: Rego unit tests, API với fixture độc lập, UI end-to-end và kiểm thử khôi phục.','Tách dữ liệu runtime khỏi Git, chuẩn hóa backup, migration và kiểm soát ghi đồng thời.','Tích hợp định danh/thiết bị tập trung, quản trị chứng thư, log tập trung và chính sách bí mật nếu triển khai thật.','Đo thời gian phản hồi với phương pháp, mẫu, môi trường và sai số rõ ràng nếu luận văn cần chỉ tiêu này; không tạo số liệu giả.'])
h('15. Kết luận kỹ thuật')
p('ZTAS PoC cho phép mô tả luồng kiểm soát truy cập dựa trên nhiều thuộc tính, kết hợp ZTAS, OPA, lưu trữ và audit. Điểm quan trọng trong đánh giá là chứng minh các quyết định bằng kịch bản thực nghiệm và nêu rõ phạm vi hệ thống. Các điều kiện về thiết bị, MFA, phân vùng theo đơn vị, độ bền dữ liệu, HTTPS và vận hành cần được kiểm thử hoặc mở rộng trước khi xem xét áp dụng ngoài môi trường mô phỏng.')

h('16. Phân tích chuyên sâu mã nguồn và lý do thiết kế')
p('Chương này đi từ từng lớp dữ liệu tới luồng gọi hàm thực tế. Những đoạn mã được trích ngắn để giải thích cơ chế; khi tái sử dụng cần đối chiếu toàn bộ file và phiên bản commit. Mô tả lý do thiết kế là phân tích dựa trên cách hiện thực, không khẳng định động cơ của tác giả ngoài những gì mã thể hiện.')
h('16.1. Cấu trúc AccessSubject: nhận diện người yêu cầu',2)
code('struct AccessSubject {\n    std::string username;\n    std::string role;\n    int auth_level = 1;\n    std::vector<std::string> allowed_device_ids;\n    long long account_expires_at = 0;\n    // reader_device_id, reader_location_id, mfa_challenge_id...\n    std::string organization_unit;\n    std::vector<std::string> assigned_tasks;\n    long long credential_version = 0;\n};')
p('Trong include/ztas/authorization/access_types.hpp, AccessSubject gom thông tin đã được dịch vụ xác thực liên kết với một người dùng. Việc đóng gói thành struct giúp các hàm truyền cùng một đối tượng thay vì truyền riêng hàng chục tham số, giảm nguy cơ gọi nhầm thứ tự. Tuy nhiên giá trị trong struct chỉ đáng tin khi nó được tạo từ nguồn đã xác thực; một bản AccessSubject do công cụ test tự dựng không chứng minh danh tính của người dùng thật.')
p('username dùng để liên hệ với tài khoản và audit. role là mã vai trò dùng đối chiếu policies/roles.json; role là chữ thường, ví dụ manager hoặc admin. auth_level biểu thị mức bảo đảm xác thực hiện tại, mặc định là 1. Vai trò và auth_level là hai trục độc lập: manager không tự có auth_level 2 chỉ vì role cho phép xem xét tài liệu cấp 3.')
p('allowed_device_ids là danh sách device_id được tài khoản sử dụng. Việc dùng vector phản ánh một tài khoản có thể gắn nhiều thiết bị. Dấu * được policy chấp nhận là phạm vi toàn bộ thiết bị, nên phải được cấp có chủ đích; trong kiểm thử cần tách rõ quyền quản trị thiết bị và quyền đọc nội dung. account_expires_at dùng Unix epoch và giá trị 0 biểu thị không hết hạn theo quy ước của code; không nhầm với thời hạn token.')
p('reader_device_id và reader_location_id mang ngữ cảnh phiên đọc. mfa_challenge_id liên kết tới trạng thái Step-up. organization_unit và assigned_tasks phục vụ quyết định đơn vị/nhiệm vụ. credential_version cho phép backend bác bỏ token cũ khi thay đổi thông tin xác thực. Khi sửa các trường này, cần kiểm tra đồng thời issue_token, verify_token, PolicyClient và các handler liên quan.')
h('16.2. ProtectedResource, AccessRequest và AccessDecision',2)
code('struct ProtectedResource {\n    std::string id;\n    std::string sensitivity;\n    int level = 1;\n    std::string content;\n    std::string organization_unit;\n    std::string required_task;\n};')
p('ProtectedResource là mô tả một tài nguyên: id là khóa logic như internal_document, sensitivity là nhãn, level là số cấp, content là nội dung mẫu ở một số luồng, organization_unit và required_task là thông tin phạm vi. Trong main.cpp, các hằng kInternalDocument, kConfidentialDocument và các hằng cùng nhóm ánh xạ tài nguyên tương ứng. Policy OPA cũng tra cứu data.resources theo id: thay đổi chỉ một trong hai nơi có thể tạo sự không nhất quán.')
p('AccessRequest là gói dữ liệu dùng cho quyết định: subject, device_id, location_id, device_key_verified, source_ip, source_ip_verified, resource và action. Các trường verified được ZTAS tính trước khi gửi; OPA nhìn thấy giá trị đúng/sai chứ không nắm bằng chứng vật lý. Cách tách này cho phép OPA tập trung vào quy tắc, nhưng an toàn của toàn bộ hệ thống phụ thuộc nơi tạo các cờ đó.')
p('AccessDecision trả effect, rule_id, reason_code, severity, policy_version, các mức xác thực và resource_id. Tách effect khỏi reason_code giúp giao diện phân biệt hành động cần làm với nguyên nhân; rule_id và policy_version giúp truy vết. policy_available tách sự cố OPA khỏi một quyết định DENY bình thường, ngăn hệ thống báo giả rằng một kịch bản bảo mật đã được policy từ chối.')
h('16.3. Khởi tạo dịch vụ trong main.cpp',2)
p('Hàm main đọc cấu hình bằng env_or_default, kiểm tra APP_TOKEN_SECRET có độ dài tối thiểu, tạo các thư mục tài liệu và khởi tạo những đối tượng dùng chung. Những đường dẫn như USERS_FILE, DEVICES_POLICY_FILE, DATA_STORE_FILE, DOCUMENT_STORAGE_DIRECTORY có giá trị mặc định nên có thể chạy PoC mà không phải nhập mọi biến. Đây là cấu hình mặc định, không có nghĩa có thể dùng nguyên trạng cho môi trường thật.')
p('Các handler của cpp-httplib bắt tham chiếu đến service như auth_service, audit_logger và access_service. Cách này giúp tất cả yêu cầu dùng cùng đối tượng trong vòng đời main. Vì HTTP server có thể xử lý nhiều yêu cầu, trạng thái chia sẻ phải được bảo vệ phù hợp. Một mutex thành viên chỉ bảo vệ những thao tác đi qua chính mutex đó; nó không tự đồng bộ các service khác hoặc tiến trình khác cùng ghi một tệp.')
code('const std::string users_file =\n    env_or_default("USERS_FILE", "data/users.json");\nconst AuthService auth_service(users_file, token_secret);\n// Sau đó server đăng ký các handler sử dụng auth_service.')
p('Khi bổ sung service: khai báo header, xác định vòng đời biến trong main, khởi tạo với cấu hình cần thiết, inject tham chiếu vào handler, kiểm soát song song và viết test lỗi khởi tạo. Tránh để handler lưu tham chiếu tới đối tượng cục bộ đã bị hủy.')
h('16.4. PBKDF2: tạo và kiểm tra hash mật khẩu',2)
code('constexpr int iterations = 200000;\nunsigned char salt[16];\nunsigned char derived[32];\nRAND_bytes(salt, sizeof(salt));\nPKCS5_PBKDF2_HMAC(password.c_str(), /* ... */,\n    iterations, EVP_sha256(), sizeof(derived), derived);')
p('Đây là trích đoạn rút gọn của create_password_hash, không phải đoạn có thể biên dịch nguyên văn. Trình tự thực tế là sinh salt ngẫu nhiên bằng RAND_bytes, chạy PBKDF2-HMAC-SHA256 với mật khẩu, salt và 200.000 vòng, rồi lưu chuỗi gồm thuật toán, số vòng, salt và kết quả dẫn xuất ở dạng hex. Salt giúp hai mật khẩu giống nhau không nhất thiết tạo cùng bản ghi hash; chi phí PBKDF2 làm tăng chi phí thử mật khẩu hàng loạt.')
p('verify_secret tách chuỗi theo dấu $, kiểm tra định dạng và số vòng tối thiểu, giải mã salt, tính lại PBKDF2 và so sánh bằng CRYPTO_memcmp sau khi kiểm tra độ dài. Không được đưa password vào audit; dữ liệu hash vẫn nhạy cảm vì có thể bị tấn công dò mật khẩu ngoại tuyến. Mã hiện có chính sách mật khẩu tối thiểu 6 ký tự, chữ hoa và ký tự đặc biệt; đây là quy tắc trong PoC, không mặc định phù hợp triển khai thực.')
p('Nếu muốn thay số vòng hoặc thuật toán, không chỉ đổi hằng số: cần phương án hỗ trợ xác thực hash cũ, nâng cấp hash sau đăng nhập, đo tác động hiệu năng, kiểm tra khả năng tương thích OpenSSL và quy trình phục hồi tài khoản. Không tự thay đổi hash trực tiếp khi chưa hiểu dữ liệu hiện tại.')
h('16.5. Token phiên: tạo, ký và xác minh',2)
code('const long long token_expiry = subject.account_expires_at > 0\n    ? std::min(now + 900, subject.account_expires_at)\n    : now + 900;\nconst std::string encoded_payload = base64url_encode(payload.dump());\nreturn encoded_payload + "." + sign(encoded_payload, token_secret_);')
p('issue_token dựng payload chứa sub, role, auth_level, danh sách thiết bị, unit, tasks, credential_version, iat và exp. Nếu tài khoản có hạn, token không vượt quá hạn tài khoản; nếu không, thời hạn token là 900 giây. Đây là định dạng token do dự án hiện thực với payload và chữ ký, không nên gọi là JWT chuẩn khi chưa kiểm chứng đầy đủ cấu trúc và khả năng tương thích JWT.')
p('base64url chỉ là mã hóa biểu diễn, không mã hóa bí mật. Payload token có thể được giải mã bởi người sở hữu token; vì vậy không đặt mật khẩu, Device Key hoặc mã MFA vào payload. Chữ ký dùng để phát hiện sửa đổi khi bí mật ký được giữ an toàn. APP_TOKEN_SECRET bị lộ hoặc dùng lại không kiểm soát có thể làm mất ý nghĩa xác minh chữ ký.')
p('verify_token tách token tại dấu chấm cuối, tính lại chữ ký, so sánh và giải mã payload; tiếp đó kiểm tra exp, hạn tài khoản và auth_level. Hàm còn đọc users.json để xác nhận user còn tồn tại, role và credential_version phù hợp. Điểm này hỗ trợ vô hiệu hóa token khi tài khoản bị xóa hoặc phiên bản credential thay đổi; nó không xóa token trên máy khách và phải dựa vào việc endpoint thực sự gọi verify_token.')
h('16.6. Xác thực thiết bị: key, IP và browser proof',2)
p('DeviceRegistry::verify nhận device_id và device_key. Nếu thiếu một trong hai, hàm trả false; nếu đủ, đọc credentials, tìm thiết bị, yêu cầu active và gọi verify_secret với key_hash. try/catch trả false khi file hoặc dữ liệu không hợp lệ, giúp lỗi đọc không tự biến thành cho phép. Hàm này không tự quyết định role, unit hay tài liệu được đọc.')
p('DeviceRegistry::verify_source_ip lấy allowed_ip_addresses từ device policy và so sánh chuỗi IP quan sát được với các phần tử danh sách. Cách này dễ biểu diễn trong lab nhưng dễ ảnh hưởng bởi NAT, proxy hoặc thay đổi địa chỉ. So sánh IP không phải chứng minh duy nhất về danh tính thiết bị; cần kiểm thử topology thật, chuỗi proxy và hành vi khi đổi mạng.')
p('Browser proof là một thành phần khác với Account Key và Device Key. Code có hàm hash_browser_proof dùng SHA-256 và chức năng khôi phục proof cho thiết bị đã cấp theo quy trình quản trị. Khi mô tả trong luận văn cần nêu rõ nơi lưu, cách cấp và kiểm tra proof trong luồng cụ thể; không gọi browser proof là chứng thư phần cứng hoặc khẳng định không thể sao chép nếu chưa có cơ chế chứng minh.')
h('16.7. Nguồn IP và X-Forwarded-For',2)
code('if (!trust_loopback_proxy || !is_loopback_address(remote_ip) ||\n    !request.has_header("X-Forwarded-For")) {\n    return remote_ip;\n}\nconst std::string candidate = trim_copy(\n    forwarded.substr(0, forwarded.find(\',\')));\nreturn valid_ip_address(candidate) ? candidate : remote_ip;')
p('client_source_ip lấy request.remote_addr làm giá trị gốc. Chỉ khi chế độ tin proxy bật, kết nối đến backend có nguồn loopback và header tồn tại, hàm mới xét X-Forwarded-For; sau đó lấy phần tử đầu tiên trước dấu phẩy, trim và kiểm tra là IPv4/IPv6 hợp lệ. Mục đích là để backend phía sau Caddy có thể biết địa chỉ mà proxy chuyển tiếp.')
p('Giới hạn: loopback không tự chứng minh tiến trình kết nối là Caddy, và ý nghĩa phần tử đầu tiên phụ thuộc cách proxy xử lý chuỗi header được client gửi tới. Vì vậy phải kiểm tra cấu hình Caddy thực tế, hạn chế truy cập backend, thử gửi header giả qua cả proxy và kết nối trực tiếp trong lab. Trong máy ảo NAT, địa chỉ server thấy có thể là địa chỉ trung gian.')
h('16.8. PolicyClient: chuyển yêu cầu C++ thành JSON OPA',2)
code('httplib::Client client(opa_host_, 8181);\nclient.set_connection_timeout(2, 0);\nclient.set_read_timeout(3, 0);\nconst auto response = client.Post(\n    "/v1/data/zerotrust/authz/decision",\n    request_body.dump(), "application/json");')
p('PolicyClient::decide tạo JSON có input.subject, input.device, input.context, input.resource và input.action. Các trường trong AccessRequest được ánh xạ rõ vào payload. Cổng OPA là 8181 trong hàm; opa_host lấy từ cấu hình. Hai timeout giới hạn chờ kết nối và đọc, giúp tránh đợi vô hạn, nhưng không phải cam kết toàn bộ request sẽ kết thúc chính xác trong 5 giây ở mọi điều kiện.')
p('Khi không có HTTP response, HTTP status khác 200, JSON lỗi, thiếu result hoặc thiếu effect/reason_code, hàm trả std::nullopt. Nếu hợp lệ, hàm tạo AccessDecision. Đây là ví dụ của việc dùng optional để biểu diễn không có quyết định, thay vì tự tạo PERMIT. Cần kiểm thử OPA trả result bất thường, dữ liệu sai kiểu, timeout và policy conflict để xem toàn bộ nhánh xử lý lỗi thực tế.')
p('PolicyClient::sync_devices_policy đọc policies/devices.json, yêu cầu trường devices có dạng object rồi PUT nội dung vào /v1/data/devices. Hàm trả bool theo HTTP status 2xx. Việc ghi file và đồng bộ qua HTTP là hai bước khác nhau; nếu một bước thành công còn bước kia thất bại có thể có khoảng thời gian dữ liệu không nhất quán. Audit có sự kiện báo lỗi sync và cần có quy trình khôi phục.')
h('16.9. AccessService: fail closed và ghi audit',2)
code('const auto policy_decision = policy_client_.decide(request);\nif (!policy_decision.has_value()) {\n    // ghi AUTHZ_ERROR\n    return {false, "DENY", "ZTAS-9001",\n            "OPA_UNAVAILABLE", /* các trường khác */};\n}\nAccessDecision decision = *policy_decision;\n// ghi AUTHZ_DECISION và trả decision')
p('Đoạn trên rút gọn để minh họa, không phải initializer hoàn chỉnh. Khi PolicyClient không nhận quyết định, AccessService tạo AccessDecision có policy_available=false và effect DENY, đồng thời ghi AUTHZ_ERROR. Nguyên tắc là thiếu quyết định hợp lệ không trở thành cấp quyền. Handler gọi authorize cần tiếp tục kiểm tra policy_available và không trả nội dung cho nhánh lỗi.')
p('Khi có quyết định, service thêm resource_id từ request và ghi AUTHZ_DECISION cùng role, mức xác thực, thiết bị, IP, location, effect, rule_id và reason_code. Mục đích là liên hệ đầu vào và quyết định. Audit không ghi toàn bộ secret, nhưng dữ liệu danh tính/IP vẫn cần kiểm soát truy cập và thời hạn lưu phù hợp.')
h('16.10. Rego: vì sao phải kiểm tra nhiều thuộc tính',2)
code('role_sufficient if {\n    resource_level := data.resources[input.resource.id].level\n    data.roles[input.subject.role].document_levels[_] == resource_level\n}\norganization_sufficient if {\n    input.subject.organization_unit ==\n        data.resources[input.resource.id].organization_unit\n}')
p('Trong role_sufficient, toán tử := gán resource_level từ data.resources theo ID; biểu thức [_] kiểm tra có một phần tử document_levels bằng cấp tài nguyên hay không. Đây là ma trận cấp quyền tường minh, nên không thể suy quyền từ số level của role một cách máy móc. organization_sufficient có thêm một nhánh cho tài nguyên shared; nhánh shared và nhánh đơn vị phù hợp đều có thể làm điều kiện này đúng.')
p('Các điều kiện device_registered, account_device_bound, task_sufficient, device_sufficient, location_sufficient và auth_sufficient được kết hợp trong các rule quyết định. Khi muốn thêm một điều kiện mới, phải kiểm tra đồng thời nhánh PERMIT, STEP_UP và các nhánh DENY, cũng như nguy cơ nhiều định nghĩa decision cho kết quả khác nhau. Viết một điều kiện mới nhưng không gắn vào tất cả nhánh cần thiết có thể không tạo ra hành vi như mong muốn.')
h('16.11. handle_document_request: từ handler đến nội dung',2)
p('Hàm nhận request/response và tham chiếu đến AuthService, DeviceRegistry, MfaService, AuditLogger, AccessService, DeviceDiscoveryService, SecureDataStore cùng ProtectedResource và tùy chọn stored_file. Việc tiêm các thành phần cho phép một hàm điều phối toàn bộ bước trước khi đọc tài liệu, nhưng chữ ký dài làm tăng nguy cơ nhầm tham số và khó unit-test; có thể cân nhắc một context hoặc request handler class khi tái cấu trúc.')
p('Hàm đầu tiên xác thực request, kiểm tra X-Device-ID và X-Location-ID. Nếu thiết bị bị khóa MFA, mã trả HTTP 423 và ghi audit. Nếu token có auth_level cao nhưng challenge không còn active, hệ thống từ chối phiên Step-up. Sau đó đọc Device Key nếu có, xác định source_ip và so sánh với DeviceRegistry.')
p('Một nhánh managed_reader_session cho phép coi key/IP đã xác minh khi reader_device_id và reader_location_id trong subject khớp ngữ cảnh yêu cầu. Đây là giả định tin cậy vào quá trình tạo reader session; vì thế phải kiểm thử token bị đánh cắp, thay đổi IP, khôi phục thiết bị, thu hồi và cách khóa phiên. Không thể khẳng định code luôn thực hiện xác thực độc lập Device Key và IP trên mọi lần đọc.')
p('Sau khi tạo AccessRequest, hàm gọi authorize. Với STEP_UP, nó gọi issue_challenge và trả trạng thái chờ; với PERMIT, nó đọc file hệ thống hoặc bản ghi SQLite; với DENY hoặc lỗi OPA, không trả nội dung. Khi phân tích bảo mật, kiểm tra tất cả endpoint đọc/list/upload có đi qua các bước tương ứng chứ không chỉ kiểm tra một route.')
h('16.12. MFA: cấu trúc challenge và kiểm tra ba lần sai',2)
p('StoredChallenge giữ username, role, device_id, resource_id, required_auth_level, thời gian, trạng thái mã và bộ đếm failed_attempts. issue_challenge clamp mức yêu cầu vào 2–5, xóa challenge hết hạn, tìm challenge hiện có theo username và tạo challenge mới nếu chưa có. Mã là do admin đặt qua issue_admin_code, không được tạo bằng thuật toán TOTP.')
p('fingerprint tính HMAC-SHA256 trên challenge_id, username và code bằng signing_secret_; compare dùng CRYPTO_memcmp sau khi so sánh độ dài. Mục đích là không lưu trực tiếp mã trong trạng thái challenge. Một mã ngắn vẫn cần đánh giá khả năng thử đoán, bảo vệ secret và kênh cấp mã; fingerprint không thay cho chính sách chống tấn công toàn diện.')
p('verify_challenge giữ mutex trong khi kiểm tra trạng thái và cập nhật bộ đếm. Sau lần sai thứ ba, code đánh dấu thiết bị locked và thu hồi challenge trên thiết bị, rồi lưu trạng thái khóa. Khi gỡ khóa, challenge liên quan được xóa để yêu cầu cấp mới. Cần thử đồng thời nhiều yêu cầu, restart process và lỗi ghi file để xác nhận kỳ vọng của hệ thống đối với trạng thái persistent.')
h('16.13. SQLite và chuẩn bị câu lệnh',2)
code('SELECT resource_id, zone_id, title, content\nFROM protected_documents WHERE resource_id = ?1;\n\nsqlite3_bind_text(statement, 1, resource_id.c_str(), -1, SQLITE_TRANSIENT);\nconst int result = sqlite3_step(statement);')
p('Dấu ?1 là tham số được bind, không ghép trực tiếp resource_id vào chuỗi SQL. Điều này giúp phân biệt dữ liệu đầu vào với câu lệnh SQL; SQLITE_TRANSIENT cho SQLite sao chép giá trị theo quy ước API. Khi không có hàng hoặc prepare lỗi, find_document trả nullopt; khi có hàng, code đọc các cột và finalize statement. Caller phải xử lý trường hợp nullopt, không coi đó là nội dung rỗng hợp lệ.')
p('SQLite schema dùng khóa ngoại từ protected_documents.zone_id tới data_zones.zone_id và chạy PRAGMA foreign_keys = ON. list_zones dùng LEFT JOIN và COUNT để đếm bản ghi trong bảng protected_documents. Con số này là số bản ghi mẫu SQLite, không mặc định bằng số file đã tải lên thư mục; cần kiểm tra endpoint nào hiển thị loại đếm nào trước khi ghi vào luận văn.')
h('16.14. Upload file và kiểm tra đường dẫn',2)
p('safe_document_name dùng filesystem::path để yêu cầu đầu vào là tên file, không phải đường dẫn chứa thư mục; từ chối tên rỗng, quá dài, dấu chấm và tên bắt đầu bằng dấu chấm. Kiểm tra này giảm các trường hợp đường dẫn rõ ràng như ../, nhưng cần kiểm thử thêm symlink, junction, ký tự đặc biệt, khác biệt Windows/macOS/Linux, content type và cách trình duyệt xử lý file.')
p('write_stored_file ghi nội dung vào file .uploading, sau đó rename sang tên đích; cách này giảm khả năng người đọc thấy file đích chưa ghi xong. Nếu rename thất bại, code thử xóa đích và rename lại, vì vậy việc thay thế không được coi là giao dịch hoặc backup đầy đủ. Khi hệ điều hành/file system xảy ra lỗi giữa các bước, cần kiểm tra thực nghiệm và có bản sao trước khi dùng dữ liệu quan trọng.')
h('16.15. Audit, thời gian lưu và chứng cứ',2)
p('AuditLogger::write nhận nlohmann::json, thêm timestamp_epoch rồi append một đối tượng JSON trên một dòng của file theo ngày. mutex_ bảo vệ các thao tác qua cùng đối tượng AuditLogger trong tiến trình. Định dạng JSONL thuận tiện đọc từng sự kiện nhưng bản thân nó không bảo đảm tính bất biến hoặc bảo vệ khỏi người có quyền sửa hệ thống tệp.')
p('Code đặt kRetentionDays = 5, dùng ngày cục bộ và xóa log hoạt động cũ theo điều kiện thời gian; save_day tạo bản sao trong saved-logs. Cần kiểm tra chính sách retention của bài toán triển khai thật, quyền truy cập và lưu trữ an toàn; không diễn giải snapshot là chữ ký số hoặc bằng chứng chống sửa đổi. Khi đưa ảnh log vào luận văn, giữ rule_id/reason_code nhưng che dữ liệu cá nhân và secret.')
h('16.16. Luồng thêm đơn vị và giới hạn phân vùng',2)
p('list_organizations, create_organization và assign_organization được khai báo trong AuthService và gọi qua API quản trị /api/organizations, /api/organization-assignments. Đơn vị có mã kỹ thuật và tên hiển thị; khi chuyển tài khoản, code ánh xạ hậu tố task, cập nhật organization_unit và tăng credential_version để phiên cũ không còn khớp. Một thay đổi thuộc tính có thể làm người dùng cần đăng nhập lại.')
p('Gán đơn vị cho thiết bị được lưu như thông tin quản lý trong organization_devices. Chính sách OPA hiện dùng organization_unit của subject để so với đơn vị của resource; không có cơ sở để nói đã áp dụng kiểm tra đơn vị thiết bị riêng chỉ vì giao diện hiển thị đơn vị. Tài nguyên C2–C5 hiện gắn unit-a. Muốn hỗ trợ tài liệu riêng nhiều đơn vị phải thay đồng thời mô hình tài nguyên, nơi lưu, API, policy và kiểm thử chéo đơn vị.')
h('16.17. Đọc API và xây dựng ví dụ an toàn',2)
p('Endpoint bắt đầu tại server.Get, server.Post, server.Put hoặc server.Delete trong src/main.cpp. Trước khi mô tả cách gọi một endpoint cụ thể, đọc authenticate_admin_request hoặc authenticate_request ở đầu handler, định dạng body, xác minh thiết bị, các response status và audit. API quản trị không được coi là công khai chỉ vì route có thể liệt kê trong mã.')
p('Khi minh họa bằng curl, chỉ dùng server lab, dữ liệu tổng hợp và token tạm được cấp hợp lệ; không đưa token thực vào file Word hoặc ảnh chụp. Không đặt mật khẩu trên dòng lệnh dùng chung hoặc trong lịch sử shell. Trường hợp cần xem body mẫu, tạo giá trị giả rõ ràng và chỉ rõ đó là minh họa, không thể dùng để vượt xác thực của hệ thống.')
h('16.18. Kịch bản phân tích lỗi theo từng lớp',2)
table(['Dấu hiệu','Nhánh cần đọc','Câu hỏi điều tra'],[('Đăng nhập thất bại','/api/login → AuthService::authenticate → verify_secret','Tên user tồn tại? hash đúng định dạng? tài khoản có hết hạn? Không ghi mật khẩu.'),('Đăng nhập được nhưng không đọc','handle_document_request → AccessService → OPA','Thiếu header hay ngữ cảnh reader? Device Key/IP? role, unit, task, trust và auth đã đủ?'),('Trả STEP_UP lặp lại','issue_challenge, issue_admin_code, verify_challenge','Challenge còn hạn/đã sử dụng/thu hồi? mức yêu cầu có phù hợp? đã đăng nhập lại?'),('Trả OPA_UNAVAILABLE','PolicyClient::decide và endpoint OPA','Container, cổng, timeout, JSON result hay policy conflict? Không diễn giải lỗi là DENY bình thường.'),('Tài khoản không thấy file','/api/document-files và xử lý frontend','Backend có cho phép liệt kê? thư mục đúng? tài nguyên thuộc đơn vị nào?'),('File có trong thư mục nhưng mở lỗi','safe_document_name, đường dẫn, quyền file và read handler','Tên hợp lệ? size ≤ 25 MiB? đã PERMIT? filesystem có trả lỗi?'),('Sau đổi mạng IP sai','client_source_ip, proxy và verify_source_ip','IP TCP thực là gì? X-Forwarded-For có được tin đúng? NAT có thay nguồn?')])
h('16.19. Phương pháp phát triển và kiểm thử thay đổi',2)
steps(['Tạo bản sao dữ liệu giả lập và ghi lại commit. Không sửa dữ liệu người dùng thật để tạo fixture.','Chọn một yêu cầu cụ thể; xác định biến dữ liệu xuyên suốt frontend, handler, service, policy và audit.','Viết kiểm thử cho hành vi hợp lệ, đầu vào thiếu/sai, từ chối, OPA không khả dụng và thu hồi.','Thực hiện thay đổi tối thiểu; đọc diff, biên dịch và chạy các kiểm thử liên quan.','Chạy lại năm kịch bản đề cương và kiểm thử hồi quy qua UI/API; lưu commit, cấu hình và kết quả.','Chỉ sau khi kết quả ổn định mới cập nhật README, sơ đồ và kết luận; không biến kỳ vọng thành số liệu thực nghiệm.'])
p('Ví dụ thêm một loại tài nguyên không thể chỉ thêm một option HTML. Cần định nghĩa resource_id và sensitivity, bổ sung policy, ánh xạ zone, kho lưu, endpoint xử lý và kiểm thử vai trò/trust/MFA. Nếu tạo hai tài nguyên khác đơn vị, phải bảo đảm mọi thao tác list/read/upload dùng đúng resource_id của tài nguyên thực tế, không chỉ quyết định theo tên hiển thị.')
h('16.20. Checklist bàn giao kỹ thuật',2)
bullets(['Nguồn: commit, nhánh, các thay đổi cục bộ và phiên bản build được ghi rõ; không kèm key hay dữ liệu cá nhân.','Triển khai: hostname, cổng đã chọn, bind backend, trạng thái OPA và CA được kiểm tra trên cả server và client.','Quyền: role, unit, task, device binding, trust, location và MFA đều có ca cho phép lẫn từ chối.','Dữ liệu: SQLite, JSON, file và audit được sao lưu phù hợp; đã có bài thử phục hồi trên bản sao.','Vận hành: quy trình cấp lại key, thu hồi, gỡ khóa và đổi mật khẩu có người chịu trách nhiệm.','Luận văn: có bảng kết quả thực tế, thời gian, ảnh, log đã che bí mật, giới hạn và hướng phát triển.'])

h('Phụ lục A. Danh mục API và cách đọc')
p('Danh sách được trích từ các lệnh server.Get/Post/Put/Delete trong src/main.cpp tại commit khảo sát. Việc có endpoint không đồng nghĩa endpoint được phép gọi ẩn danh; phải đọc handler tương ứng để biết yêu cầu xác thực, body và tác động. Không thử các thao tác thay đổi trên dữ liệu thật.')
source=(ROOT/'src/main.cpp').read_text(encoding='utf-8')
routes=[]
for n,line in enumerate(source.splitlines(),1):
    m=re.search(r'server\.(Get|Post|Put|Delete)\((?:R"\()?"([^"\s]+)',line)
    if m: routes.append((m.group(1).upper(),m.group(2),str(n)))
for start in range(0,len(routes),18):
    table(['Phương thức','Đường dẫn / biểu thức route','Dòng main.cpp'],routes[start:start+18])
h('Phụ lục B. Danh mục hàm C++ theo module')
p('Danh mục dưới đây được trích tự động từ định nghĩa lớp trong src; đây là chỉ mục tra cứu chữ ký, không thay thế việc đọc nội dung hàm, kiểm tra tiền điều kiện và giá trị trả về. Số dòng theo commit a71df7b. Các hàm cục bộ không gắn tên lớp không được liệt kê đầy đủ.')
for rel in ['src/identity/auth_service.cpp','src/identity/mfa_service.cpp','src/device/device_registry.cpp','src/device/device_management_service.cpp','src/device/device_discovery_service.cpp','src/device/enrollment_code_service.cpp','src/policy/policy_client.cpp','src/authorization/access_service.cpp','src/data/secure_data_store.cpp','src/audit/audit_logger.cpp']:
    text=(ROOT/rel).read_text(encoding='utf-8'); entries=[]
    for n,line in enumerate(text.splitlines(),1):
        if re.search(r'\b(?:AuthService|MfaService|DeviceRegistry|DeviceManagementService|DeviceDiscoveryService|EnrollmentCodeService|PolicyClient|AccessService|SecureDataStore|AuditLogger)::\w+\s*\(',line):
            entries.append((str(n),line.strip()[:130]))
    if entries:
        h(rel,2); table(['Dòng','Định nghĩa / chữ ký bắt đầu'],entries)
h('Phụ lục C. Cấu hình và xử lý sự cố')
table(['Hiện tượng','Kiểm tra','Hướng xử lý'],[('Không mở web sau build','Build không tự chứng minh dịch vụ đang chạy; kiểm tra /health, cổng và log.','Dùng lệnh deploy/run theo README, không mở firewall tùy tiện.'),('HTTPS lỗi CA','Kiểm tra hostname, cổng, CA được tin cậy và thời hạn.','Cài CA đúng qua kênh tin cậy; tránh bỏ qua cảnh báo.'),('OPA không đáp ứng','Kiểm tra Docker, container, port loopback và log.','Khôi phục OPA; yêu cầu tài liệu phải fail closed.'),('DENY thiết bị','Đọc registered, lifecycle, key/IP, binding và location.','Điều chỉnh đúng theo phê duyệt; không làm suy yếu policy để có PASS.'),('DENY tài liệu','Đọc role, unit, task, trust, location và auth_level.','Chỉnh fixture hoặc quyền phù hợp mục tiêu và ghi minh chứng.'),('git pull bị chặn','data/users.json và policies/devices.json có thể là trạng thái runtime.','Sao lưu và so sánh; không reset cứng làm mất dữ liệu.'),('MFA khóa','Kiểm tra lock thiết bị và số lần sai.','Admin gỡ khóa; tạo challenge mới; mã cũ không sử dụng lại.')])
h('Phụ lục D. Mẫu phiếu ghi nhận kiểm thử')
table(['Trường','Nội dung cần ghi'],[('Mã ca và mục tiêu','TC-01…; nêu điều kiện cần chứng minh.'),('Môi trường','Commit, server/client, OPA, cổng và thời điểm.'),('Dữ liệu mô phỏng','Role, unit, task, device, trust, location, resource, auth_level; không ghi secret.'),('Các bước','Chuẩn bị → thao tác → thu nhận phản hồi → đọc audit.'),('Kết quả dự kiến','Effect, reason_code hoặc điều kiện cho phép.'),('Kết quả thực tế','Effect, reason_code, rule_id, HTTP status; kèm vị trí minh chứng.'),('Đánh giá','PASS/FAIL/ERROR và giải thích; OPA lỗi không đồng nghĩa DENY đúng.'),('Người thực hiện / ngày','Ghi theo thực tế; không tự điền khi chưa chạy.')])
p('Tài liệu tham chiếu nội bộ: README.md; CMakeLists.txt; docker-compose.yml; src/main.cpp; include/ztas/authorization/access_types.hpp; src/identity/auth_service.cpp; src/identity/mfa_service.cpp; src/device/; src/authorization/access_service.cpp; src/policy/policy_client.cpp; src/data/secure_data_store.cpp; src/audit/audit_logger.cpp; policies/authz.rego, roles.json, resources.json, locations.json; tools/ztas_scenario_test.cpp. Các file dữ liệu nhạy cảm chỉ được mô tả cấu trúc và chức năng, không sao chép giá trị.')
doc.save(OUTPUT)
print('DOCX:',OUTPUT)
print('paragraphs:',len(doc.paragraphs),'tables:',len(doc.tables),'routes:',len(routes))
