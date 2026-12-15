#include <QtWidgets>
#include <windows.h>
#include <functional>
#include "frontend_settings.hpp"
#include "frontend_library.hpp"
#include "core.hpp"
#include "runner.hpp"
#include "audio_win32.hpp"
#include "display.hpp"
#include "host_pad.hpp"
#include "performance_metrics.hpp"
#include "d3d11_presenter.hpp"
#include "d3d11_gpu_backend.hpp"
#include <fstream>
namespace fs=std::filesystem;
static QString qs(const std::wstring& s){return QString::fromStdWString(s);}
static fs::path fp(const QString& s){return fs::path(s.toStdWString());}


static QString n(uint64_t v){return QString::number(qulonglong(v));}
static QString f1(double v){return QString::number(v,'f',1);}
static QString hx(uint32_t v){return QString("0x%1").arg(v,8,16,QChar('0'));}
static std::vector<uint8_t> readFile(const fs::path& p){
 std::ifstream f(p,std::ios::binary);if(!f)throw std::runtime_error("Không mở được file");
 return std::vector<uint8_t>(std::istreambuf_iterator<char>(f),{});
}
// Native child window that Direct3D draws into; Qt itself never paints it.
struct D3DView:QWidget{
 std::function<void()> draw;
 explicit D3DView(QWidget* parent):QWidget(parent){
  setAttribute(Qt::WA_DontCreateNativeAncestors);setAttribute(Qt::WA_NativeWindow);
  setAttribute(Qt::WA_PaintOnScreen);setAttribute(Qt::WA_NoSystemBackground);hide();
 }
 QPaintEngine* paintEngine()const override{return nullptr;}
 void paintEvent(QPaintEvent*)override{if(draw)draw();}
};
struct Screen:QWidget{
 QImage image;bool stretch=false,hardware=false,integer=false;QString osd; // on-screen metrics; empty = hidden
 avopsui::PresentOptions options;avopsui::D3D11Presenter presenter;
 avopsui::D3D11GpuBackend* gpu=nullptr;ps1::DisplayView gpuView; // GPU-only session: VRAM and every primitive live on the GPU
 D3DView* d3d=new D3DView(this);
 QLabel* overlay=new QLabel(this); // QPainter cannot draw over Direct3D, so the OSD is its own window
 Screen(){
  overlay->setAttribute(Qt::WA_DontCreateNativeAncestors);overlay->setAttribute(Qt::WA_NativeWindow);
  overlay->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
  overlay->setStyleSheet("background:#000000;color:#7CFF9B;padding:6px 8px");overlay->move(6,6);overlay->hide();
  d3d->draw=[this]{drawHardware();};
 }
 bool usingHardware()const{if(gpu)return !gpu->failed();return hardware&&!presenter.failed()&&!image.isNull();}
 // Call after any change to the image, the OSD or the display settings.
 void refresh(){
  const bool hw=usingHardware();d3d->setGeometry(rect());d3d->setVisible(hw);
  overlay->setVisible(hw&&!osd.isEmpty());
  if(hw){overlay->setText(osd);overlay->adjustSize();overlay->raise();d3d->update();}else update();
 }
 void drawHardware(){
  const HWND window=reinterpret_cast<HWND>(d3d->winId());RECT client{};if(!GetClientRect(window,&client))return;
  if(gpu){ // everything was drawn on the GPU; only scan-out and scaling happen here
   const auto g=ps1::fit_display(client.right,client.bottom,stretch,integer?gpuView.height:0);
   const RECT where{g.x,g.y,g.x+g.width,g.y+g.height};
   if(!gpu->present(window,gpuView,where,options)&&gpu->failed())QTimer::singleShot(0,this,[this]{refresh();});
   return;
  }
  if(image.isNull())return;
  const auto r=ps1::fit_display(client.right,client.bottom,stretch,integer?unsigned(image.height()):0);
  const RECT target{r.x,r.y,r.x+r.width,r.y+r.height};
  if(presenter.present(window,reinterpret_cast<const uint32_t*>(image.constBits()),unsigned(image.width()),unsigned(image.height()),target,options))return;
  // Retry a failed frame; after repeated failures fall back to QPainter (outside this paint event).
  if(presenter.failed())QTimer::singleShot(0,this,[this]{refresh();});
  else if(FAILED(presenter.last_error()))d3d->update();
 }
 void resizeEvent(QResizeEvent*)override{refresh();}
 void paintEvent(QPaintEvent*)override{
  QPainter p(this);p.fillRect(rect(),Qt::black);if(image.isNull()||usingHardware())return;
  const qreal dpr=devicePixelRatioF(); // integer scaling is counted in physical pixels
  const auto r=ps1::fit_display(qRound(width()*dpr),qRound(height()*dpr),stretch,integer?unsigned(image.height()):0);
  p.drawImage(QRectF(r.x/dpr,r.y/dpr,r.width/dpr,r.height/dpr),image);
  if(osd.isEmpty())return;
  p.setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
  const QRect box=p.boundingRect(rect().adjusted(14,12,-14,-12),Qt::AlignTop|Qt::AlignLeft,osd);
  p.fillRect(box.adjusted(-8,-6,8,6),QColor(0,0,0,175));p.setPen(QColor("#7CFF9B"));p.drawText(box,Qt::AlignLeft,osd);
 }
};
struct EmuWindow:QMainWindow{
 Screen* view=new Screen;std::function<void()> closing;
 EmuWindow(){setCentralWidget(view);resize(960,760);setMinimumSize(480,360);}
 void closeEvent(QCloseEvent* e)override{if(closing)closing();e->accept();}
};
struct KeyButton:QPushButton{
 unsigned key=0;
 explicit KeyButton(unsigned k){set(k);setToolTip("Bấm rồi nhấn phím mới. Delete để bỏ gán.");}
 void set(unsigned k){key=k;wchar_t n[64]{};LONG code=LONG(MapVirtualKeyW(k,MAPVK_VK_TO_VSC)<<16);if(k>=0x21&&k<=0x2e)code|=1<<24;GetKeyNameTextW(code,n,64);setText(k?qs(n):"—");}
 void keyPressEvent(QKeyEvent* e)override{const unsigned k=e->nativeVirtualKey();if(k==0x2e)set(0);else if(k!=0x1b&&k!=0x12)set(k);}
};

static bool editSettings(QWidget* parent,avopsui::Preferences& v){
 QDialog d(parent);d.setWindowTitle("Cài đặt");d.resize(560,560);
 auto* tabs=new QTabWidget;auto* root=new QVBoxLayout(&d);root->addWidget(tabs);
 std::vector<std::function<void()>> apply;
 auto page=[&](const char* name){auto* w=new QWidget;auto* f=new QFormLayout(w);tabs->addTab(w,name);return f;};
 auto check=[&](QFormLayout* f,const char* label,bool& value){auto* c=new QCheckBox(label);c->setChecked(value);f->addRow(c);apply.push_back([c,&value]{value=c->isChecked();});};
 auto number=[&](QFormLayout* f,const char* label,unsigned& value,int lo,int hi){auto* s=new QSpinBox;s->setRange(lo,hi);s->setValue(int(value));f->addRow(label,s);apply.push_back([s,&value]{value=unsigned(s->value());});};
 auto* ui=page("Giao diện");
 auto* theme=new QComboBox;theme->addItems({"Tối","Sáng","AMOLED"});theme->setCurrentIndex(int(v.theme));ui->addRow("Chủ đề",theme);
 apply.push_back([&v,theme]{v.theme=avopsui::Theme(theme->currentIndex());});
 number(ui,"Màu nhấn",v.accent,0,4);number(ui,"Cỡ chữ",v.font_size,12,24);
 check(ui,"Thanh công cụ",v.show_toolbar);check(ui,"Thanh trạng thái",v.show_status);check(ui,"Hiện thông số trên màn hình game (FPS, CPU, MIPS, VBlank)",v.show_fps);
 check(ui,"Thư viện game",v.show_sidebar);check(ui,"Debugger",v.show_debugger);
 auto* emu=page("Giả lập");
 check(emu,"JIT x86-64 (thử nghiệm; cần bật CPU run nhanh)",v.cpu_jit);check(emu,"CPU run nhanh (gộp tick thiết bị khi an toàn; tự tắt khi bật Profiler/breakpoint)",v.cpu_fast_run);check(emu,"Giới hạn tốc độ",v.limit_speed);check(emu,"Khóa tốc độ theo xung máy PS1 (sửa lỗi chạy quá nhanh trên màn hình 110/120 Hz)",v.pace_device_clock);check(emu,"Ép BIOS đọc đĩa không phải PS1 (GetID luôn báo đĩa hợp lệ; vùng theo BIOS)",v.force_non_ps1_disc);check(emu,"Tắt tiếng",v.muted);check(emu,"Toàn màn hình",v.fullscreen);
 auto* gfx=page("Đồ họa");
 check(gfx,"Dựng hình 100% bằng GPU (Direct3D 11, bắt buộc GPU feature level 11_0; có hiệu lực khi chạy game mới)",v.hardware_presenter);
 auto* filter=new QComboBox;filter->addItems({"Nearest","Sharp bilinear","Bilinear"});filter->setCurrentIndex(int(v.hardware_filter));gfx->addRow("Bộ lọc (D3D11)",filter);
 apply.push_back([&v,filter]{v.hardware_filter=unsigned(filter->currentIndex());});
 check(gfx,"Scanline (D3D11; hình tối đa 288 dòng, từ 2x)",v.hardware_scanlines);check(gfx,"Phóng theo bội số nguyên chiều dọc",v.integer_scaling);check(gfx,"Kéo giãn hình",v.stretch_screen);
 auto* dbg=page("CPU debug");
 check(dbg,"Profiler",v.cpu_profiler_enabled);number(dbg,"Lấy mẫu mỗi N lệnh",v.cpu_profile_sample_interval,64,65536);
 check(dbg,"Ghi trace lệnh",v.cpu_trace_enabled);number(dbg,"Bộ đệm trace (lũy thừa 2)",v.cpu_trace_buffer_size,128,16384);
 check(dbg,"Dừng khi gặp lệnh reserved",v.cpu_break_on_reserved);check(dbg,"Dừng khi có exception",v.cpu_break_on_exception);
 check(dbg,"Bật breakpoint PC",v.cpu_pc_breakpoint_enabled);
 auto* pc=new QLineEdit(QString::number(v.cpu_pc_breakpoint_address,16));dbg->addRow("Địa chỉ PC (hex)",pc);
 apply.push_back([&v,pc]{v.cpu_pc_breakpoint_address=pc->text().toUInt(nullptr,16);});
 check(dbg,"Ghi log chẩn đoán",v.cpu_diagnostic_logging);
 auto* pad=page("Bàn phím");
 const char* names[16]={"Select","L3","R3","Start","Lên","Phải","Xuống","Trái","L2","R2","L1","R1","Tam giác","Tròn","Chéo","Vuông"};
 for(int i=0;i<16;i++){if(i==1||i==2)continue;auto* b=new KeyButton(v.keyboard_keys[i]);pad->addRow(names[i],b);apply.push_back([&v,b,i]{v.keyboard_keys[i]=b->key;});}
 check(pad,"Bỏ qua hướng đối nghịch",v.neutral_opposites);
 auto* box=new QDialogButtonBox(QDialogButtonBox::Save|QDialogButtonBox::Cancel);root->addWidget(box);
 const auto original=v;
 QObject::connect(box,&QDialogButtonBox::rejected,&d,&QDialog::reject);
 QObject::connect(box,&QDialogButtonBox::accepted,&d,[&]{for(auto& f:apply)f();std::wstring e;if(avopsui::validate_preferences(v,e))d.accept();else{QMessageBox::warning(&d,"Cài đặt chưa hợp lệ",qs(e));v=original;}});
 return d.exec()==QDialog::Accepted;
}

// One play session. Runner is declared last so it stops before Cpu and Bus are destroyed.
struct Machine{std::unique_ptr<avopsui::D3D11GpuBackend> gpu_backend; /* declared first: destroyed last */ ps1::Bus bus;ps1::Cpu cpu{bus};ps1::MachineMutex mutex;ps1::Runner runner{cpu,mutex};};

struct Window:QMainWindow{
 using Lock=std::lock_guard<ps1::MachineMutex>;
 fs::path prefsPath=avopsui::user_preferences_path();avopsui::Preferences prefs;
 avopsui::GameLibrary library{prefsPath.parent_path()/L"library.tsv"};bool libraryOk=false;
 std::unique_ptr<Machine> m;ps1::AudioOutput audio;ps1::HostPad pad;ps1::KeyboardPad keys;
 std::unique_ptr<EmuWindow> emu=std::make_unique<EmuWindow>();
 fs::path current;bool running=false,currentExe=false;uint16_t forced=0;
 QListWidget* nav=new QListWidget;QStackedWidget* pages=new QStackedWidget;
 QListWidget* games=new QListWidget;QLineEdit* search=new QLineEdit;QComboBox* order=new QComboBox;
 QLabel *bios=new QLabel,*info=new QLabel;QPushButton *runButton=nullptr,*biosButton=nullptr;
 QTreeWidget* stats=new QTreeWidget;QPlainTextEdit* log=new QPlainTextEdit;
 QTimer timer;QElapsedTimer clock,second;ps1::DisplayFrameMetrics present;
 uint64_t lastVblank=0,baseVblank=0,baseClocks=0,baseInstr=0,baseCore=0,baseProcess=0,shown=0,baseRunnerWait=0,baseAudioWait=0;
 qint64 lastFrameNs=0;

 template<class F> void guard(F f){try{f();}catch(const std::exception& e){pause();QMessageBox::critical(this,"AVOPSEMU",e.what());}}
 QPushButton* button(QLayout* l,const QString& text,std::function<void()> f){auto* b=new QPushButton(text);l->addWidget(b);connect(b,&QPushButton::clicked,this,[this,f]{guard(f);});return b;}
 QVBoxLayout* page(const QString& name,QStyle::StandardPixmap icon){
  new QListWidgetItem(style()->standardIcon(icon),name,nav);auto* w=new QWidget;auto* v=new QVBoxLayout(w);v->setContentsMargins(24,20,24,20);v->setSpacing(12);
  auto* title=new QLabel(name);title->setObjectName("title");v->addWidget(title);pages->addWidget(w);return v;
 }
 Window(){
  setWindowTitle("AVOPSEMU");const auto loaded=avopsui::read_preferences(prefsPath);prefs=loaded.value;
  std::wstring error;libraryOk=library.load(error);
  auto* central=new QWidget;auto* root=new QHBoxLayout(central);root->setContentsMargins(0,0,0,0);root->setSpacing(0);
  nav->setObjectName("nav");nav->setFixedWidth(190);root->addWidget(nav);root->addWidget(pages,1);setCentralWidget(central);
  buildLibrary();buildStats();buildDebugger();buildSettings();
  auto* about=page("About",QStyle::SP_MessageBoxInformation);
  auto* text=new QLabel("AVOPSEMU PS1\n\nGiao diện Qt Widgets.\nPhím mặc định: mũi tên, Z, X, A, S, Q, W, E, R, Enter, Shift.\nCửa sổ game: F5 tiếp tục, F6 tạm dừng, F11 toàn màn hình, Esc thoát toàn màn hình.");text->setWordWrap(true);about->addWidget(text);about->addStretch();
  connect(nav,&QListWidget::currentRowChanged,pages,&QStackedWidget::setCurrentIndex);nav->setCurrentRow(0);
  buildEmulation();
  const QSize avail=screen()->availableGeometry().size();
  resize(std::min<int>(prefs.window_width,avail.width()),std::min<int>(prefs.window_height,avail.height()));
  if(prefs.window_maximized)setWindowState(Qt::WindowMaximized);
  applyPrefs();refresh();
  if(!loaded.error.empty())statusBar()->showMessage(qs(loaded.error));
  if(!libraryOk)statusBar()->showMessage("Không đọc được library.tsv, file cũ được giữ nguyên: "+qs(error));
  connect(&timer,&QTimer::timeout,this,[this]{tick();});timer.start(8);clock.start();second.start();
 }
 void buildLibrary(){
  auto* v=page("Library",QStyle::SP_DirHomeIcon);v->addWidget(bios);auto* top=new QHBoxLayout;v->addLayout(top);
  search->setPlaceholderText("Tìm theo tên hoặc đường dẫn");top->addWidget(search,1);order->addItems({"Tên A–Z","Chơi gần đây","Thời gian chơi"});top->addWidget(order);
  button(top,"Import Game",[this]{const auto f=QFileDialog::getOpenFileName(this,"Chọn đĩa",{},"Đĩa PS1 (*.cue *.bin *.iso)");if(f.isEmpty())return;std::wstring e;if(!library.import_game(fp(f),e))throw std::runtime_error(qs(e).toStdString());saveLibrary();refresh();});
  button(top,"Remove Game",[this]{const auto p=selected();if(p.empty())return;if(QMessageBox::question(this,"Remove Game","Xoá game khỏi thư viện? File đĩa được giữ nguyên.")!=QMessageBox::Yes)return;std::wstring e;if(!library.remove_game(p,e))throw std::runtime_error(qs(e).toStdString());saveLibrary();refresh();});
  button(top,"Refresh",[this]{if(running)return;library.stop_session();std::wstring e;libraryOk=library.load(e);if(!libraryOk)throw std::runtime_error(qs(e).toStdString());refresh();});
  games->setViewMode(QListView::IconMode);games->setIconSize({132,170});games->setGridSize({160,220});games->setResizeMode(QListView::Adjust);games->setMovement(QListView::Static);games->setWordWrap(true);v->addWidget(games,1);
  info->setWordWrap(true);info->setTextInteractionFlags(Qt::TextSelectableByMouse);v->addWidget(info);
  auto* bottom=new QHBoxLayout;v->addLayout(bottom);
  button(bottom,"Chọn BIOS",[this]{const auto f=QFileDialog::getOpenFileName(this,"Chọn BIOS",{},"BIOS (*.bin)");if(f.isEmpty())return;if(readFile(fp(f)).size()!=512*1024)throw std::runtime_error("BIOS phải đúng 512 KiB");prefs.bios_path=f.toStdWString();save();select();});
  button(bottom,"Đổi cover",[this]{const auto p=selected();if(p.empty())return;const auto f=QFileDialog::getOpenFileName(this,"Cover",{},"Ảnh (*.png *.jpg *.bmp)");if(f.isEmpty())return;std::wstring e;if(!library.set_cover(p,fp(f),e))throw std::runtime_error(qs(e).toStdString());saveLibrary();refresh();});
  button(bottom,"Tuỳ chọn game",[this]{gameOptions();});
  button(bottom,"Mở homebrew EXE",[this]{const auto f=QFileDialog::getOpenFileName(this,"EXE PS1",{},"PS-X EXE (*.exe)");if(!f.isEmpty())start(fp(f),true);});
  biosButton=button(bottom,"Chạy BIOS (không đĩa)",[this]{start({},false);});
  bottom->addStretch();runButton=button(bottom,"▶  Run",[this]{start(selected(),false);});runButton->setObjectName("primary");
  connect(search,&QLineEdit::textChanged,this,[this]{refresh();});connect(order,&QComboBox::currentIndexChanged,this,[this]{refresh();});
  connect(games,&QListWidget::itemSelectionChanged,this,[this]{select();});
 }
 fs::path selected()const{const auto s=games->selectedItems();return s.empty()?fs::path{}:fp(s.first()->data(Qt::UserRole).toString());}
 void refresh(){
  const auto keep=selected();games->clear();auto list=library.entries();const int by=order->currentIndex();
  std::sort(list.begin(),list.end(),[&](const auto& a,const auto& b){if(by==1)return a.last_played_utc>b.last_played_utc;if(by==2)return a.play_seconds>b.play_seconds;return qs(a.title).localeAwareCompare(qs(b.title))<0;});
  for(const auto& g:list){
   const QString title=qs(g.title),path=qs(g.path.wstring()),needle=search->text();
   if(!title.contains(needle,Qt::CaseInsensitive)&&!path.contains(needle,Qt::CaseInsensitive))continue;
   QPixmap cover(qs(g.cover_path));
   if(cover.isNull()){cover=QPixmap(132,170);cover.fill(QColor("#2a3142"));QPainter p(&cover);p.setPen(QColor("#aab4cc"));p.drawText(cover.rect(),Qt::AlignCenter,title.left(2).toUpper());}
   auto* item=new QListWidgetItem(QIcon(cover),title,games);item->setData(Qt::UserRole,path);item->setToolTip(path);
   if(g.path==keep)item->setSelected(true);
  }
  select();
 }
 void select(){
  const bool ok=!prefs.bios_path.empty()&&fs::exists(prefs.bios_path)&&fs::file_size(prefs.bios_path)==512*1024;
  bios->setText(ok?"BIOS sẵn sàng: "+qs(fs::path(prefs.bios_path).filename().wstring()):"Chưa có BIOS hợp lệ. Bấm Chọn BIOS.");
  const auto* g=library.find(selected());runButton->setEnabled(g&&ok);biosButton->setEnabled(ok);
  if(!g){info->setText(library.entries().empty()?"Thư viện trống. Bấm Import Game để thêm đĩa.":"Chọn một game để xem thông tin.");return;}
  info->setText(QString("%1\n%2\nSerial: %3   Vùng: %4   Đã chơi: %5 phút%6").arg(qs(g->title),qs(g->path.wstring()),g->serial.empty()?QString("Not Available"):qs(g->serial),g->region.empty()?QString("Not Available"):qs(g->region),n(library.playtime_seconds(*g)/60),QString(fs::exists(g->path)?"":"\nKhông tìm thấy file đĩa.")));
 }
 void gameOptions(){
  const auto* g=library.find(selected());if(!g)return;const auto path=g->path;
  QDialog d(this);d.setWindowTitle("Tuỳ chọn game");auto* v=new QVBoxLayout(&d);
  auto add=[&](const char* t,bool on){auto* c=new QCheckBox(t);c->setChecked(on);v->addWidget(c);return c;};
  auto* use=add("Dùng tuỳ chọn riêng",g->has_host_overrides);auto* limit=add("Giới hạn tốc độ",g->limit_speed);auto* mute=add("Tắt tiếng",g->muted);
  auto* box=new QDialogButtonBox(QDialogButtonBox::Save|QDialogButtonBox::Cancel);v->addWidget(box);
  connect(box,&QDialogButtonBox::accepted,&d,&QDialog::accept);connect(box,&QDialogButtonBox::rejected,&d,&QDialog::reject);
  if(d.exec()!=QDialog::Accepted)return;std::wstring e;
  if(!library.set_host_overrides(path,use->isChecked(),limit->isChecked(),mute->isChecked(),e))throw std::runtime_error(qs(e).toStdString());saveLibrary();
 }
 void buildStats(){
  auto* v=page("Performance",QStyle::SP_ComputerIcon);stats->setHeaderLabels({"Thông số","Giá trị"});stats->header()->setSectionResizeMode(0,QHeaderView::ResizeToContents);v->addWidget(stats,1);
 }
 void set(const QString& group,const QString& name,const QString& value){
  auto found=stats->findItems(group,Qt::MatchExactly);QTreeWidgetItem* g=found.empty()?new QTreeWidgetItem(stats,{group}):found.first();
  if(found.empty())g->setExpanded(group=="Performance");
  for(int i=0;i<g->childCount();i++)if(g->child(i)->text(0)==name){g->child(i)->setText(1,value);return;}
  new QTreeWidgetItem(g,{name,value});
 }
 void buildDebugger(){
  auto* v=page("Debugger",QStyle::SP_FileDialogDetailedView);auto* h=new QHBoxLayout;v->addLayout(h);
  auto show=[this](std::function<std::string(Machine&)> f){if(!m){log->setPlainText("Chưa có phiên giả lập.");return;}std::string s;{Lock l(m->mutex);s=f(*m);}log->setPlainText(QString::fromStdString(s));};
  button(h,"Chẩn đoán",[show]{show([](Machine& x){return x.cpu.diagnostic();});});
  button(h,"Instruction trace",[show]{show([](Machine& x){return x.cpu.instruction_trace_export_text();});});
  button(h,"Event log",[show]{show([](Machine& x){return x.cpu.diagnostic_log_text();});});
  button(h,"Breakpoints",[this]{settingsDialog();});
  button(h,"Lưu log",[this]{const auto f=QFileDialog::getSaveFileName(this,"Lưu log","avopsemu-log.txt");if(f.isEmpty())return;QFile file(f);const auto data=log->toPlainText().toUtf8();if(!file.open(QIODevice::WriteOnly)||file.write(data)!=data.size())throw std::runtime_error("Không lưu được log");});
  button(h,"Lưu ảnh VRAM",[this]{if(!m)return;QImage img(1024,512,QImage::Format_RGB32);{Lock l(m->mutex);for(int y=0;y<512;y++)for(int x=0;x<1024;x++)img.setPixel(x,y,0xff000000u|m->bus.gpu.rgb(x,y));}const auto f=QFileDialog::getSaveFileName(this,"Lưu VRAM","vram.png","PNG (*.png)");if(!f.isEmpty()&&!img.save(f))throw std::runtime_error("Không lưu được ảnh");});
  log->setReadOnly(true);log->setLineWrapMode(QPlainTextEdit::NoWrap);log->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));v->addWidget(log,1);
 }
 void settingsDialog(){if(editSettings(this,prefs)){save();applyPrefs();select();}}
 void buildSettings(){
  auto* v=page("Settings",QStyle::SP_FileDialogContentsView);
  button(v,"Mở cài đặt",[this]{settingsDialog();});
  button(v,"Phím: mũi tên + Z/X/A/S",[this]{keys.preset(false);prefs.keyboard_keys=keys.keys;prefs.wasd_profile=false;save();});
  button(v,"Phím: WASD + J/K/U/I",[this]{keys.preset(true);prefs.keyboard_keys=keys.keys;prefs.wasd_profile=true;save();});
  button(v,"Nhập cài đặt",[this]{const auto f=QFileDialog::getOpenFileName(this,"Nhập",{},"INI (*.ini)");if(f.isEmpty())return;const auto r=avopsui::read_preferences(fp(f));if(!r.found||!r.error.empty())throw std::runtime_error("File cài đặt không hợp lệ");prefs=r.value;save();applyPrefs();select();});
  button(v,"Xuất cài đặt",[this]{const auto f=QFileDialog::getSaveFileName(this,"Xuất","avopsemu-settings.ini","INI (*.ini)");std::wstring e;if(!f.isEmpty()&&!avopsui::write_preferences(fp(f),prefs,e))throw std::runtime_error(qs(e).toStdString());});
  button(v,"Khôi phục mặc định CPU debug",[this]{avopsui::restore_cpu_defaults(prefs);save();applyPrefs();});
  v->addStretch();
 }
 void buildEmulation(){
  auto* bar=emu->addToolBar("Phiên chơi");bar->setMovable(false);
  auto act=[&](const QString& t,QKeySequence k,std::function<void()> f){auto* a=bar->addAction(t);a->setShortcut(k);connect(a,&QAction::triggered,this,[this,f]{guard(f);});};
  act("Resume",Qt::Key_F5,[this]{resume();});act("Pause",Qt::Key_F6,[this]{pause();});
  act("Reset",{},[this]{start(current,currentExe);});act("Stop",{},[this]{emu->close();});
  act("Fullscreen",Qt::Key_F11,[this]{emu->isFullScreen()?emu->showNormal():emu->showFullScreen();});
  act("Thử Start 1s",{},[this]{hold(3);});act("Thử Cross 1s",{},[this]{hold(14);});
  auto* esc=new QShortcut(Qt::Key_Escape,emu.get());connect(esc,&QShortcut::activated,this,[this]{if(emu->isFullScreen())emu->showNormal();});
  emu->closing=[this]{pause();library.stop_session();saveLibrary();refresh();nav->setCurrentRow(0);show();raise();activateWindow();};
 }
 void hold(unsigned bit){forced=uint16_t(1u<<bit);QTimer::singleShot(1000,this,[this]{forced=0;});}
 void start(const fs::path& path,bool exe){
  if(exe&&path.empty())return;pause(); // empty disc path = BIOS only
  library.stop_session();
  auto fresh=std::make_unique<Machine>();
  if(prefs.hardware_presenter){ // GPU-only: no software fallback on purpose
   auto backend=std::make_unique<avopsui::D3D11GpuBackend>();std::string why;
   if(!backend->initialize(why))throw std::runtime_error("Không khởi tạo được bộ dựng GPU Direct3D 11: "+why);
   fresh->gpu_backend=std::move(backend); // attached below, after boot: boot_bios/boot_disc replace the whole Bus (and its Gpu)
  }
  if(exe)ps1::load_exe(fresh->bus,fresh->cpu,readFile(path));
  else{const auto image=readFile(prefs.bios_path);if(image.size()!=512*1024)throw std::runtime_error("BIOS phải đúng 512 KiB");ps1::boot_bios(fresh->bus,fresh->cpu,image);if(!path.empty()){fresh->bus.cd.mount(path);ps1::boot_disc(fresh->bus,fresh->cpu,false);}}
  if(fresh->gpu_backend)fresh->bus.gpu.backend=fresh->gpu_backend.get();
  m=std::move(fresh);current=path;currentExe=exe;lastVblank=0;present.reset();configure();
  emu->setWindowTitle((path.empty()?QString("BIOS"):qs(path.filename().wstring()))+" – AVOPSEMU");emu->view->image={};emu->view->gpu=m->gpu_backend.get();
  if(!emu->isVisible()){prefs.fullscreen?emu->showFullScreen():emu->show();}emu->activateWindow();resume();
 }
 void resume(){
  if(running||!m||!emu->isVisible())return;
  bool limit=prefs.limit_speed,mute=prefs.muted;
  if(const auto* g=library.find(current);g&&g->has_host_overrides){limit=g->limit_speed;mute=g->muted;}
  {Lock l(m->mutex);m->bus.spu.audio.clear();m->bus.sio[0].connected=true;m->bus.sio[0].host_input=&pad;}
  audio.set_muted(mute);if(!audio.open(m->bus.spu,m->mutex))statusBar()->showMessage("Không mở được âm thanh");
  m->runner.start(limit,prefs.pace_device_clock);running=true;if(!currentExe&&!current.empty())library.begin_session(current);baseline();
 }
 void pause(){if(!running)return;m->runner.stop();audio.close();running=false;pad.clear();library.pause_session();saveLibrary();emu->view->osd.clear();emu->view->refresh();set("Performance","Trạng thái","Đã dừng");}
 // Kernel + user time of this process, in 100 ns units (all threads).
 static uint64_t processTime(){
  FILETIME created,ended,kernel,user;if(!GetProcessTimes(GetCurrentProcess(),&created,&ended,&kernel,&user))return 0;
  auto wide=[](const FILETIME& t){return (uint64_t(t.dwHighDateTime)<<32)|t.dwLowDateTime;};return wide(kernel)+wide(user);
 }
 void baseline(){baseRunnerWait=m->runner.machine_lock_wait_nanoseconds();baseAudioWait=audio.machine_lock_wait_nanoseconds();baseProcess=processTime();shown=0;Lock l(m->mutex);baseVblank=m->bus.gpu.vblank_events;baseClocks=m->bus.cd.clocks;baseInstr=m->cpu.instructions;baseCore=m->runner.core_time_nanoseconds();second.restart();}
 void tick(){
  if(emu->isActiveWindow()){keys.sample([](unsigned k){return (GetAsyncKeyState(int(k))&0x8000)!=0;},true);pad.publish(uint16_t(keys.buttons()&~forced));}
  else{keys.release();pad.clear();}
  if(!running)return;
  if(!m->runner.active()||m->runner.debugger_paused_at_break()){
   const auto error=m->runner.error();std::string why;{Lock l(m->mutex);why=error.empty()?m->cpu.debug_break_description():error+"\n"+m->cpu.diagnostic();}
   pause();log->setPlainText(QString::fromStdString(why));nav->setCurrentRow(2);show();raise();return;
  }
  if(m->gpu_backend&&m->gpu_backend->failed()){const auto why=m->gpu_backend->error();pause();log->setPlainText(QString::fromStdString(why));nav->setCurrentRow(2);show();raise();return;}
  // Input is polled every 8 ms; the machine lock is only taken when a new frame can be due.
  if(m->gpu_backend&&clock.nsecsElapsed()-lastFrameNs>=14000000){
   bool fresh=false;ps1::DisplayView view;
   {Lock l(m->mutex);if(m->bus.gpu.vblank_events!=lastVblank){lastVblank=m->bus.gpu.vblank_events;view=ps1::display_view(m->bus.gpu);fresh=true;}}
   if(fresh){lastFrameNs=clock.nsecsElapsed();emu->view->gpuView=view;emu->view->refresh();present.record_submission(uint64_t(lastFrameNs),25000000);shown++;}
  }else if(clock.nsecsElapsed()-lastFrameNs>=14000000){
   bool fresh=false;QImage img(emu->view->image.size().isEmpty()?QSize(320,240):emu->view->image.size(),QImage::Format_RGB32); // allocate outside the lock
   {Lock l(m->mutex);if(m->bus.gpu.vblank_events!=lastVblank){lastVblank=m->bus.gpu.vblank_events;const auto view=ps1::display_view(m->bus.gpu);
     if(img.width()!=int(view.width)||img.height()!=int(view.height))img=QImage(int(view.width),int(view.height),QImage::Format_RGB32);
     ps1::display_pixels(m->bus.gpu,view,reinterpret_cast<uint32_t*>(img.bits()));fresh=true;}}
   if(fresh){lastFrameNs=clock.nsecsElapsed();emu->view->image=img;emu->view->refresh();present.record_submission(uint64_t(lastFrameNs),25000000);shown++;}
  }
  if(second.elapsed()>=1000)sample();
 }
 void sample(){
  const double sec=second.elapsed()/1000.0;const QString na="Not Available";
  std::vector<std::array<QString,3>> rows;rows.reserve(64);
  auto row=[&](const QString& g,const QString& k,const QString& v){rows.push_back({g,k,v});};
  {Lock l(m->mutex);auto& b=m->bus;auto& c=m->cpu;const auto core=m->runner.core_time_nanoseconds();const auto p=present.summary();
   row("Performance","Trạng thái","Đang chạy");row("Performance","FPS giả lập (VBlank/s)",f1((b.gpu.vblank_events-baseVblank)/sec));
   row("Performance","Tốc độ so với PS1",f1((b.cd.clocks-baseClocks)/sec/338688.0)+" %");row("Performance","MIPS",f1((c.instructions-baseInstr)/sec/1e6));
   row("Performance","Frame time hiển thị TB / p95",p.intervals?f1(p.average_ms)+" / "+f1(p.p95_ms)+" ms":na);
   row("CPU","PC",hx(c.pc));row("CPU","Số lệnh",n(c.instructions));
   {const auto& rs=c.run_stats;const double all=double(rs.deferred+rs.exact);
    row("CPU","CPU run: lệnh gộp tick (tích lũy)",all>0?f1(100.0*double(rs.deferred)/all)+" % — "+n(rs.phases)+" pha, "+n(rs.syncs)+" lần đồng bộ MMIO":na);}row("CPU","Thời gian luồng core",f1((core-baseCore)/sec/1e7)+" %");const uint64_t now=processTime();
   const QString hostCpu=now&&baseProcess?f1((now-baseProcess)/1e7/sec/std::max(1,QThread::idealThreadCount())*100)+" %":na;
   row("CPU","CPU host của AVOPSEMU (trên mọi luồng)",hostCpu);
   // VBlank model of the core: video clock = CPU * 11/7, fixed line length and line count.
   const bool pal=b.gpu.display[3]&8;const unsigned lines=pal?314:263,width=pal?3406:3413;
   const QString model=QString(pal?"PAL ":"NTSC ")+n(lines)+" dòng, "+QString::number(33868800.0*11/7/(double(width)*lines),'f',2)+" Hz";
   const QString vrate=f1((b.gpu.vblank_events-baseVblank)/sec);
   row("GPU","Bộ dựng",m->gpu_backend?"GPU 100% (Direct3D 11)":"CPU");if(m->gpu_backend)row("GPU","Draw call D3D11 (tích lũy)",n(m->gpu_backend->draw_calls()));row("GPU","Mô hình VBlank",model);row("GPU","Dòng hiện tại",n(b.gpu.video_line)+(b.gpu.video_vblank?" (đang VBlank)":" (đang hiển thị)"));
   emu->view->osd=prefs.show_fps?QString("Bộ dựng       ")+(emu->view->gpu?"GPU 100% (Direct3D 11)":(emu->view->usingHardware()?"Direct3D 11 (chỉ hiển thị)":"Qt (CPU)"))+"\nFPS hiển thị  "+f1(shown/sec)+"\nVBlank/s      "+vrate+"\nMô hình       "+model+"\nCPU host      "+hostCpu+"\nLuồng core    "+f1((core-baseCore)/sec/1e7)+" %\nMIPS          "+f1((c.instructions-baseInstr)/sec/1e6):QString();
   row("GPU","Khung video",n(b.gpu.video_frames));row("GPU","VBlank",n(b.gpu.vblank_events));row("GPU","GP0 words",n(b.gpu.words));row("GPU","Polygon / Rect / Line",n(b.gpu.polygons)+" / "+n(b.gpu.rectangles)+" / "+n(b.gpu.line_segments));
   row("Memory","RAM / VRAM / Scratchpad (dung lượng)",n(b.ram.size()/1024)+" KiB / "+n(b.gpu.vram.size()*2/1024)+" KiB / "+n(b.scratch.size())+" B");row("Memory","Mức sử dụng",na);
   row("Audio","Sample rate SPU","44100 Hz");row("Audio","Thiết bị",audio.ready()?(audio.muted_state()?"Tắt tiếng":"Sẵn sàng"):"Lỗi");row("Audio","Buffer (frames)",n(audio.buffered_frames()));row("Audio","Underrun / Drop",n(audio.underruns())+" / "+n(audio.dropped()));row("Audio","Voice đang phát",n(b.spu.active_voices()));
   row("CD-ROM","Đang đọc / bận / CDDA",QString(b.cd.reading?"có":"không")+" / "+(b.cd.busy?"có":"không")+" / "+(b.cd.playing?"có":"không"));row("CD-ROM","LBA",n(b.cd.lba));row("CD-ROM","Sector đã đọc",n(b.cd.sectors_read));row("CD-ROM","Lệnh",n(b.cd.commands));
   for(int i=0;i<7;i++)row("DMA",QString("Kênh %1 (control / địa chỉ)").arg(i),hx(b.dma[i].control)+" / "+hx(b.dma[i].address));row("DMA","Tổng word",n(b.dma_words));row("DMA","Thống kê theo kênh","Not Implemented");
   for(int i=0;i<3;i++)row("Timers & IRQ",QString("Timer %1 (count / mode / target)").arg(i),n(b.timers[i].count)+" / "+hx(b.timers[i].mode)+" / "+n(b.timers[i].target));row("Timers & IRQ","I_STAT / I_MASK",hx(b.irq_status)+" / "+hx(b.irq_mask));row("Timers & IRQ","Số ngắt CPU",n(c.interrupts));
   const auto& q=c.profile_counters;auto ns=[&](uint64_t v){return q.sampled_steps?n(v/q.sampled_steps)+" ns":na+" (bật Profiler)";};
   row("Profiler","Cả bước",ns(q.step_ns));row("Profiler","Fetch",ns(q.fetch_ns));row("Profiler","Decode",ns(q.decode_ns));row("Profiler","Execute",ns(q.execute_ns));row("Profiler","Thiết bị",ns(q.device_tick_ns));row("Profiler","GPU raster (tổng)",f1(b.gpu.raster_time_ns/1e6)+" ms");
  }
  row("CPU","Runner chờ khóa máy",f1((m->runner.machine_lock_wait_nanoseconds()-baseRunnerWait)/sec/1e7)+" %");
  row("Audio","Luồng âm thanh chờ khóa",f1((audio.machine_lock_wait_nanoseconds()-baseAudioWait)/sec/1e7)+" %");
  for(const auto& r:rows)set(r[0],r[1],r[2]);
  emu->view->refresh();
  baseline();
 }
 void applyPrefs(){
  const char* accents[]={"#5b8cff","#2fbf9b","#c77dff","#ff9f43","#ff5d73"};
  const bool light=prefs.theme==avopsui::Theme::Light,black=prefs.theme==avopsui::Theme::Amoled;
  const QString bg=light?"#f3f5f9":black?"#000000":"#141824",panel=light?"#ffffff":black?"#0b0b0f":"#1d2332",fg=light?"#1b2030":"#e6e9f2",accent=accents[prefs.accent%5];
  qApp->setStyleSheet(QString("QWidget{background:%1;color:%3;font-size:%5px}#title{font-size:26px;font-weight:600}#nav{background:%2;border:0;padding:12px 8px}#nav::item{padding:11px;border-radius:8px}"
   "QListWidget,QTreeWidget,QPlainTextEdit,QLineEdit,QSpinBox,QComboBox,QToolBar{background:%2;border:0;border-radius:8px;padding:6px}QPushButton,QToolButton{background:%2;border-radius:7px;padding:8px 14px}"
   "QPushButton:hover,QPushButton:focus,QToolButton:hover,QListWidget::item:selected{background:%4;color:#0b0e14}#primary{background:%4;color:#0b0e14;font-weight:600}#primary:disabled{background:%2;color:#6b7288}").arg(bg,panel,fg,accent,QString::number(prefs.font_size)));
  emu->view->stretch=prefs.stretch_screen;emu->view->integer=prefs.integer_scaling;emu->view->hardware=prefs.hardware_presenter;
  emu->view->options={prefs.hardware_filter,prefs.hardware_scanlines};if(!prefs.hardware_presenter)emu->view->presenter.reset();
  if(!prefs.show_fps)emu->view->osd.clear();emu->view->refresh();keys.keys=prefs.keyboard_keys;keys.neutral_opposites=prefs.neutral_opposites;keys.release();pad.clear();audio.set_muted(prefs.muted);configure();
 }
 void configure(){
  if(!m)return;
  ps1::CpuDebugOptions o;o.profiler_enabled=prefs.cpu_profiler_enabled;o.profile_sample_interval=prefs.cpu_profile_sample_interval;
  o.instruction_trace_enabled=prefs.cpu_trace_enabled;o.trace_buffer_size=prefs.cpu_trace_buffer_size;
  o.break_on_reserved_instruction=prefs.cpu_break_on_reserved;o.break_on_cpu_exception=prefs.cpu_break_on_exception;
  o.pc_breakpoint_enabled=prefs.cpu_pc_breakpoint_enabled;o.pc_breakpoint_address=prefs.cpu_pc_breakpoint_address;o.diagnostic_logging=prefs.cpu_diagnostic_logging;
  std::string err;Lock l(m->mutex);m->cpu.fast_run_enabled=prefs.cpu_fast_run;m->cpu.jit_enabled=prefs.cpu_jit;m->bus.cd.force_licensed=prefs.force_non_ps1_disc;if(!m->cpu.configure_debug(o,err))statusBar()->showMessage(QString::fromStdString(err));
 }
 void save(){std::wstring e;if(!avopsui::write_preferences(prefsPath,prefs,e))QMessageBox::warning(this,"Không lưu được cài đặt",qs(e));}
 void saveLibrary(){std::wstring e;if(libraryOk&&!library.save(e))statusBar()->showMessage(qs(e));}
 void closeEvent(QCloseEvent* e)override{
  if(emu->isVisible())emu->close();
  pause();prefs.window_maximized=isMaximized();if(!isMaximized()){prefs.window_width=width();prefs.window_height=height();}
  save();e->accept();
 }
};
int main(int argc,char** argv){
 QApplication app(argc,argv);app.setStyle("Fusion");
 try{Window w;w.show();return app.exec();}
 catch(const std::exception& e){QMessageBox::critical(nullptr,"AVOPSEMU",e.what());return 1;}
}
