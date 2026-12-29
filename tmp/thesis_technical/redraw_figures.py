from pathlib import Path
from PIL import Image, ImageDraw, ImageFont
from docx import Document
from docx.shared import Cm
from docx.enum.text import WD_ALIGN_PARAGRAPH
from docx.oxml.ns import qn

BASE=Path(r'E:\ZTAS_PoC\tmp\thesis_technical')
SOURCE=Path(r'E:\Bao_cao_luan_van\Tai_lieu_ky_thuat_ZTAS_PoC_ban_chi_tiet.docx')
OUTPUT=BASE/'Tai_lieu_ky_thuat_ZTAS_so_do_chi_tiet.docx'
W,H=2400,1450
font=ImageFont.truetype(r'C:\Windows\Fonts\arial.ttf',43)
small=ImageFont.truetype(r'C:\Windows\Fonts\arial.ttf',38)
bold=ImageFont.truetype(r'C:\Windows\Fonts\arialbd.ttf',51)
label=ImageFont.truetype(r'C:\Windows\Fonts\arialbd.ttf',38)
C={'navy':'#153454','blue':'#dfeeff','purple':'#efe8fa','green':'#e4f3e8','yellow':'#fff0d2','red':'#fde7e9','line':'#526a80','muted':'#3d5369','white':'#ffffff'}

def canvas(tag):
    im=Image.new('RGB',(W,H),'#ffffff'); d=ImageDraw.Draw(im)
    d.rounded_rectangle((12,12,W-12,H-12),radius=22,outline='#c8d6e3',width=4)
    d.rectangle((35,32,60,90),fill='#326ab0'); d.text((80,38),tag,font=bold,fill=C['navy'])
    return im,d
def panel(d,xy,title,lines,fill='blue'):
    x1,y1,x2,y2=xy
    d.rounded_rectangle(xy,radius=22,fill=C[fill],outline='#8295a8',width=4)
    def fit(text, fontfile, size):
        available=x2-x1-56
        while size > 24:
            candidate=ImageFont.truetype(fontfile,size)
            if d.textlength(text,font=candidate) <= available: return candidate
            size-=1
        raise ValueError('text too wide: '+text)
    titlefont=fit(title,r'C:\Windows\Fonts\arialbd.ttf',51)
    d.text((x1+28,y1+20),title,font=titlefont,fill=C['navy'])
    y=y1+87
    for line in lines:
        linefont=fit(line,r'C:\Windows\Fonts\arial.ttf',43)
        d.text((x1+28,y),line,font=linefont,fill=C['muted']); y+=57
    if y-14>y2: raise ValueError(f'overflow {title}: {y}>{y2}')
def arrow(d,points,text=None,tx=None,ty=None):
    d.line(points,fill=C['line'],width=7,joint='curve')
    x1,y1=points[-2]; x2,y2=points[-1]; s=18
    if abs(x2-x1)>abs(y2-y1):
        direction=1 if x2>x1 else -1; tri=[(x2,y2),(x2-direction*s,y2-s//2),(x2-direction*s,y2+s//2)]
    else:
        direction=1 if y2>y1 else -1; tri=[(x2,y2),(x2-s//2,y2-direction*s),(x2+s//2,y2-direction*s)]
    d.polygon(tri,fill=C['line'])
    if text: d.text((tx,ty),text,font=small,fill=C['muted'],stroke_width=5,stroke_fill='white')

def arch():
    im,d=canvas('KIẾN TRÚC TRIỂN KHAI ZTAS PoC')
    d.rounded_rectangle((40,115,570,1140),radius=20,outline='#8cabc9',width=4)
    d.text((70,130),'MÁY KHÁCH',font=label,fill='#35638d')
    d.rounded_rectangle((615,115,2350,1140),radius=20,outline='#93b4a6',width=4)
    d.text((645,130),'MÁY CHỦ / MÔI TRƯỜNG LAB',font=label,fill='#3c7660')
    panel(d,(90,260,500,560),'Trình duyệt',['Đăng nhập','Chọn và xem tài liệu','Gửi yêu cầu truy cập'],'blue')
    panel(d,(670,260,1060,560),'Caddy',['HTTPS + CA nội bộ','Reverse proxy'],'yellow')
    panel(d,(1190,235,1660,585),'Dịch vụ ZTAS',['Xác thực + ngữ cảnh','Thực thi quyết định','Tạo / kiểm tra Step-up'],'green')
    panel(d,(1820,260,2280,560),'OPA / Rego',['Đánh giá chính sách','PERMIT / DENY','STEP_UP'],'purple')
    arrow(d,[(500,380),(670,380)],'HTTPS',530,325)
    arrow(d,[(1060,380),(1190,380)],'HTTP',1080,325)
    arrow(d,[(1660,360),(1820,360)],'input',1700,305)
    arrow(d,[(1820,445),(1660,445)],'kết quả',1680,465)
    panel(d,(670,760,1130,1010),'Danh tính / cấu hình',['users.json, devices.json','device_credentials.json'],'blue')
    panel(d,(1190,760,1660,1010),'Kho tài liệu',['SQLite: dữ liệu mẫu','Tệp theo phân vùng'],'green')
    panel(d,(1820,760,2280,1010),'Nhật ký',['Quyết định + thao tác','JSONL theo ngày'],'yellow')
    arrow(d,[(1320,585),(1320,690),(900,690),(900,760)])
    arrow(d,[(1425,585),(1425,760)])
    arrow(d,[(1530,585),(1530,690),(2050,690),(2050,760)])
    d.text((70,1210),'Cổng HTTPS được chọn khi deploy; OPA mặc định 8181, backend thường bind loopback :8020.',font=font,fill=C['muted'])
    d.text((70,1280),'HTTPS bảo vệ đường truyền; việc cấp quyền tài liệu vẫn do ZTAS và OPA thực hiện.',font=font,fill=C['muted'])
    im.save(BASE/'diagram_arch_detail.png')

def policy():
    im,d=canvas('ĐÁNH GIÁ MỖI YÊU CẦU ĐỌC TÀI LIỆU')
    panel(d,(60,170,530,380),'01  Yêu cầu',['Phiên + tài nguyên','Thiết bị + vùng mạng'],'blue')
    panel(d,(710,170,1200,380),'02  ZTAS kiểm tra',['Phiên, thiết bị, IP','Tạo AccessRequest'],'green')
    panel(d,(1370,170,1900,380),'03  OPA / Rego',['Role, unit, task','Trust, mạng, MFA'],'purple')
    arrow(d,[(530,275),(710,275)]); arrow(d,[(1200,275),(1370,275)])
    panel(d,(130,690,680,900),'PERMIT',['Cho phép đọc tài liệu','Ghi quyết định + sự kiện'],'green')
    panel(d,(900,690,1450,900),'DENY',['Không trả nội dung','Lưu reason_code / rule_id'],'red')
    panel(d,(1670,690,2220,900),'STEP_UP',['Tạo / dùng challenge','Chờ admin cấp mã'],'yellow')
    arrow(d,[(1510,380),(1510,530),(405,530),(405,690)])
    arrow(d,[(1635,380),(1635,570),(1175,570),(1175,690)])
    arrow(d,[(1760,380),(1945,380),(1945,690)])
    d.rounded_rectangle((260,1080,2140,1270),radius=20,fill='#f3f6f9',outline='#c6d2dc',width=3)
    d.text((300,1110),'Sau xác thực bổ sung, yêu cầu được đánh giá lại;',font=font,fill=C['navy'])
    d.text((300,1175),'OPA lỗi hoặc thiếu quyết định: ZTAS từ chối an toàn, không trả tài liệu.',font=font,fill=C['navy'])
    im.save(BASE/'diagram_policy_detail.png')

def storage():
    im,d=canvas('MÔ HÌNH DỮ LIỆU VÀ CÁC KHO LƯU RIÊNG')
    panel(d,(100,180,820,440),'SQLite: data/ztas.db',['data_zones: mã, tên, độ nhạy','protected_documents: nội dung mẫu','Khóa ngoại: zone_id → data_zones'],'purple')
    panel(d,(900,180,1630,440),'Tài khoản và đơn vị',['data/users.json','Role, unit, task, liên kết thiết bị','Lưu hash; không lưu mật khẩu rõ'],'blue')
    panel(d,(1710,180,2300,440),'Chính sách thiết bị',['policies/devices.json','Trạng thái, trust, location','Được OPA sử dụng'],'green')
    panel(d,(100,690,820,950),'File tài liệu',['data/documents/<zone>/','public, internal, confidential,','secret, restricted'],'green')
    panel(d,(900,690,1630,950),'Định danh thiết bị',['data/device_credentials.json','Key hash và trạng thái','runtime/devices: cấu hình cấp phát'],'yellow')
    panel(d,(1710,690,2300,950),'Audit',['data/logs/*.jsonl','data/saved-logs/','Thời gian lưu mặc định: 5 ngày'],'blue')
    d.rounded_rectangle((120,1100,2280,1300),radius=20,fill='#f5f7fa',outline='#c7d4df',width=3)
    d.text((160,1130),'Các ô là nhóm lưu trữ riêng, không phải các bảng SQLite có quan hệ khóa ngoại.',font=font,fill=C['navy'])
    d.text((160,1195),'Sao lưu / khôi phục cần xét đồng thời JSON, SQLite, tệp tài liệu và nhật ký.',font=font,fill=C['navy'])
    im.save(BASE/'diagram_storage_detail.png')

def enrollment():
    im,d=canvas('LUỒNG CẤP PHÁT THIẾT BỊ MỚI')
    panel(d,(70,180,620,410),'01  Admin tạo tài khoản',['Chọn role, unit, nhiệm vụ','Nhận Account Key một lần'],'blue')
    panel(d,(940,180,1480,410),'02  Máy khách yêu cầu',['Nhập tài khoản, mật khẩu','và Account Key'],'yellow')
    panel(d,(1770,180,2310,410),'03  Hàng chờ',['ZTAS ghi nhận yêu cầu','Chưa tự cấp quyền đọc'],'purple')
    arrow(d,[(620,290),(940,290)]); arrow(d,[(1480,290),(1770,290)])
    panel(d,(1770,820,2310,1050),'04  Admin xét duyệt',['Xác định thiết bị','Cấu hình trust, vùng mạng'],'green')
    panel(d,(940,820,1480,1050),'05  Cấp phát',['Gắn tài khoản – thiết bị','Cập nhật cấu hình / policy'],'blue')
    panel(d,(70,820,620,1050),'06  Yêu cầu đọc',['Kiểm tra phiên và thiết bị','OPA vẫn quyết định'],'yellow')
    arrow(d,[(2040,410),(2040,820)]); arrow(d,[(1770,935),(1480,935)]); arrow(d,[(940,935),(620,935)])
    d.text((100,1210),'Account Key xác nhận yêu cầu cấp phát; Device Key và browser proof có vai trò riêng.',font=font,fill=C['muted'])
    im.save(BASE/'diagram_enroll_detail.png')

def sqlite_er():
    im,d=canvas('QUAN HỆ HAI BẢNG TRONG SQLITE')
    panel(d,(100,260,1040,700),'data_zones',['PK  zone_id             TEXT','display_name           TEXT NOT NULL','sensitivity             TEXT NOT NULL','description             TEXT NOT NULL'],'blue')
    panel(d,(1350,260,2300,700),'protected_documents',['PK  resource_id         TEXT','FK  zone_id             TEXT NOT NULL','title                   TEXT NOT NULL','content                 TEXT NOT NULL'],'green')
    arrow(d,[(1040,490),(1350,490)],'1 : N',1150,420)
    d.rounded_rectangle((150,910,2250,1210),radius=22,fill='#f4f7fa',outline='#c7d4df',width=3)
    d.text((195,950),'PK: khóa chính     FK: khóa ngoại     NOT NULL: bắt buộc có giá trị',font=font,fill=C['navy'])
    d.text((195,1020),'protected_documents.zone_id tham chiếu data_zones.zone_id.',font=font,fill=C['navy'])
    d.text((195,1090),'File tải lên nằm trong data/documents, không phải BLOB trong bảng này.',font=font,fill=C['muted'])
    im.save(BASE/'diagram_sqlite_er_detail.png')

def mfa():
    im,d=canvas('STEP-UP VÀ XỬ LÝ NHẬP SAI MÃ')
    panel(d,(60,150,550,370),'01  Truy cập',['Mức xác thực chưa đủ','OPA trả STEP_UP'],'blue')
    panel(d,(760,150,1270,370),'02  Challenge',['ZTAS tạo hoặc trả','yêu cầu hiện có'],'purple')
    panel(d,(1500,150,2050,370),'03  Admin cấp mã',['Mã theo quy tắc PoC','Chuyển qua kênh phù hợp'],'yellow')
    arrow(d,[(550,260),(760,260)]); arrow(d,[(1270,260),(1500,260)])
    panel(d,(1500,720,2050,940),'04  Người dùng nhập',['MfaService kiểm tra','thời hạn và fingerprint'],'blue')
    panel(d,(760,720,1270,940),'Mã hợp lệ',['Nâng mức xác thực','Đánh giá lại policy'],'green')
    panel(d,(60,720,550,940),'Sai 3 lần',['Khóa thiết bị','Thu hồi challenge'],'red')
    arrow(d,[(1775,370),(1775,720)]); arrow(d,[(1500,830),(1270,830)],'đúng',1330,765)
    arrow(d,[(1650,940),(1650,1030),(305,1030),(305,940)],'sai 3 lần',880,975)
    d.rounded_rectangle((100,1120,2250,1300),radius=18,fill='#f4f7fa',outline='#c7d4df',width=3)
    d.text((140,1155),'Admin gỡ khóa → người dùng cần challenge mới; mã cũ không được dùng lại.',font=font,fill=C['navy'])
    d.text((140,1215),'Mã do admin cấp thủ công là cơ chế PoC, không mặc định tương đương TOTP / FIDO2.',font=font,fill=C['muted'])
    im.save(BASE/'diagram_mfa_detail.png')

arch(); storage(); policy(); enrollment(); mfa(); sqlite_er()
doc=Document(SOURCE)
replacement=[BASE/'diagram_arch_detail.png', BASE/'diagram_storage_detail.png', BASE/'diagram_policy_detail.png']
assert len(doc.inline_shapes)==3
for shape,path in zip(doc.inline_shapes,replacement):
    blip=shape._inline.xpath('.//a:blip')[0]
    part=doc.part.related_parts[blip.get(qn('r:embed'))]
    part._blob=path.read_bytes()
    shape.width=Cm(15.7); shape.height=Cm(15.7*H/W)

def add_figure_before(anchor, path, caption):
    target=next((p for p in doc.paragraphs if p.text.startswith(anchor)),None)
    if target is None: raise ValueError('missing anchor '+anchor)
    figure=doc.add_paragraph(); figure.alignment=WD_ALIGN_PARAGRAPH.CENTER
    figure.paragraph_format.keep_with_next=True
    figure.add_run().add_picture(str(path),width=Cm(15.7))
    cap=doc.add_paragraph(caption,style='Caption'); cap.alignment=WD_ALIGN_PARAGRAPH.CENTER
    target._p.addprevious(figure._p); target._p.addprevious(cap._p)

add_figure_before('6.2.',BASE/'diagram_enroll_detail.png','Hình 6.1. Luồng cấp phát và phê duyệt thiết bị mới')
add_figure_before('8.2.',BASE/'diagram_mfa_detail.png','Hình 8.1. Luồng xác thực bổ sung và khóa thiết bị')
add_figure_before('4.2.',BASE/'diagram_sqlite_er_detail.png','Hình 4.2. Quan hệ giữa hai bảng SQLite')
doc.save(OUTPUT)
print('OUTPUT',OUTPUT,'images',len(doc.inline_shapes))
