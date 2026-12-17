#include "main_window.hpp"
#include "services/operator_style.hpp"
#include "services/csv_conversion.hpp"
#include "services/ddc_discovery.hpp"
#include "services/card_manager.hpp"
#include "services/session_store.hpp"
#include "services/runtime_paths.hpp"
#include "helper_packs.hpp"
#include "ui_rt_channel_body.h"
#include "widgets/startup_splash.hpp"
#ifdef Q_OS_WIN
#include <windows.h>
#include <shellapi.h>
#endif
void Window::rescanDdc(QLabel *target) {
  if(discoveryRunning){toast("A DDC scan is already running");return;}
  discoveryRunning=true;QPointer<QLabel> label=target;if(label)label->setText("Inspecting Windows device and runtime evidence…");
  auto watcher=new QFutureWatcher<QJsonObject>(this);
  connect(watcher,&QFutureWatcher<QJsonObject>::finished,this,[this,watcher,label]{auto result=watcher->result();
    if(result.value("runtime_probe_blocked").toBool())for(auto i=hardwareDiscovery.constBegin();i!=hardwareDiscovery.constEnd();++i)
      if((i.key().startsWith("runtime_")&&i.key()!="runtime_probe_blocked"&&i.key()!="runtime_probe_message")||i.key().startsWith("provider_")||i.key()=="qualification"||i.key()=="automatic_approved")result.insert(i.key(),i.value());
    QJsonArray helpers;for(const auto &pack:aero::discoverDdcHelperPacks())helpers.append(QJsonObject{{"manifest",QString::fromStdWString(pack.manifest.wstring())},{"id",QString::fromStdString(pack.id)},{"helper_path",QString::fromStdWString(pack.helperPath.wstring())},{"runtime_path",QString::fromStdWString(pack.runtimePath.wstring())},{"error",QString::fromStdString(pack.error)},{"software_verified",pack.softwareVerified},{"automatic_approved",pack.automaticApproved}});result["helper_packs"]=helpers;
    if(backend.captureConfig.backend==aero::DdcBackend::HelperX86&&!backend.captureConfig.helperPack.empty()) {
      const auto pack=aero::readDdcHelperPack(backend.captureConfig.helperPack);const bool valid=pack.error.empty()&&pack.softwareVerified;
      result.remove("runtime_probe_error");result["runtime_detected"]=!pack.runtimePath.empty();result["runtime_loadable"]=false;result["provider_available"]=valid;result["runtime_available"]=valid;result["automatic_approved"]=pack.automaticApproved;
      result["runtime_path"]=QString::fromStdWString(pack.runtimePath.wstring());result["runtime_sha256"]=QString::fromStdString(pack.runtimeSha256);result["runtime_architecture"]="x86";result["provider_id"]=QString::fromStdString(pack.id);result["provider_path"]=QString::fromStdWString(pack.helperPath.wstring());
      result["helper_sha256"]=QString::fromStdString(pack.helperSha256);result["helper_manifest"]=QString::fromStdWString(pack.manifest.wstring());result["header_sha256"]=QString::fromStdString(pack.headerSha256);result["qualification"]=pack.automaticApproved?"Qualified matrix receipt":"NOT RUN";
      result["runtime_stage"]=valid?"helper_pack_verified":"helper_pack_rejected";result["runtime_message"]=valid?"Exact x86 helper/runtime software receipts verified; SDK open remains untested":QString::fromStdString(pack.error);
      result["runtime_selection_error"]=valid?QString():QString::fromStdString(pack.error);
    }
    hardwareDiscovery=result;discoveryRunning=false;saveConnectionEvidence();
    applicationEvent("ddc_discovery","",hardwareDiscovery);if(label)label->setText(desktop::discoverySummary(hardwareDiscovery));
    toast(hardwareDiscovery.value("physical_presence").toString()=="unknown"?"DDC scan incomplete; hardware presence unknown":QString("DDC scan complete: %1 matching Windows device(s). Logical assignments require Card Manager.").arg(hardwareDiscovery.value("detected_devices").toInt()));watcher->deleteLater();
    if(connectAfterDiscovery){connectAfterDiscovery=false;connectionAssignmentsFresh=true;connectDevices();}
  });
  const auto path=QString::fromStdWString(backend.captureConfig.runtime.wstring());
  const bool probe=!connecting&&!backend.acquisition.connected()&&!backend.acquisition.active()&&!savingSession;
  if(QStandardPaths::isTestModeEnabled()&&hardwareDiscovery.value("sdk_fixture").toBool()) {
    const auto fixture=hardwareDiscovery;watcher->setFuture(QtConcurrent::run([fixture]{return fixture;}));
  }else watcher->setFuture(QtConcurrent::run([path,probe]{return desktop::discoverDdc(path,probe);}));
}
void Window::openCardManager() {
  if(discoveryRunning){toast("Wait for the DDC scan to finish before opening Card Manager.");return;}
  if(connecting||backend.acquisition.connected()||backend.acquisition.active()||savingSession){toast("Disconnect devices and finish saving before changing Card Manager assignments.");return;}
  const auto location=desktop::locateCardManager(settings.value("ddcCardManagerPath").toString());
  if(location.path.isEmpty()){applicationEvent("ddc_card_manager_not_found",location.error);toast(location.error);return;}
  const auto result=desktop::launchCardManager(location.path);
  applicationEvent("ddc_card_manager_launch",location.path,{{"launched",result.launched},{"cancelled",result.cancelled},{"error_code",int(result.errorCode)},{"process_id",int(result.processId)},{"message",result.message}});
  if(!result.launched){toast(result.message);return;}
  cardManagerRefreshPending=true;
  if(!cardManagerReactivation)cardManagerReactivation=connect(qApp,&QGuiApplication::applicationStateChanged,this,[this](Qt::ApplicationState state){
    if(state==Qt::ApplicationActive&&cardManagerRefreshPending){cardManagerRefreshPending=false;QTimer::singleShot(600,this,[this]{if(!discoveryRunning)rescanDdc();});}
  });
  toast("Card Manager opened. Verify logical assignments there, then return to AeroTrace; devices remain disconnected.");
}
void Window::beginSaveProgress() {
  const auto generation=++saveProgressGeneration;
  QTimer::singleShot(300,this,[this,generation]{
    if(!savingSession||generation!=saveProgressGeneration)return;
    auto panel=new QDialog(this,Qt::Dialog|Qt::CustomizeWindowHint|Qt::WindowTitleHint);
    panel->setObjectName("saveProgressPanel");panel->setWindowTitle("Saving recording");panel->setModal(false);panel->setMinimumWidth(360);
    auto body=new QVBoxLayout(panel);saveProgressLabel=new QLabel(sessionSaveState,panel);body->addWidget(saveProgressLabel);
    const bool animate=desktop::startupMotionEnabled();
    if(animate) {
      auto indicator=new QProgressBar(panel);
      indicator->setProperty("operatorBusy",true);
      indicator->setRange(0,0);
      indicator->setTextVisible(false);
      body->addWidget(indicator);
      panel->setWindowOpacity(0);
    }
    auto note=new QLabel("The raw recording is kept in the recording archive.",panel);note->setWordWrap(true);body->addWidget(note);
    saveProgress=panel;panel->setAttribute(Qt::WA_DeleteOnClose);panel->show();
    if(animate){
      auto fade=new QPropertyAnimation(panel,"windowOpacity",panel);
      fade->setDuration(desktop::operatorTransitionMs);fade->setStartValue(0.0);fade->setEndValue(1.0);
      fade->setEasingCurve(QEasingCurve::OutCubic);fade->start(QAbstractAnimation::DeleteWhenStopped);
    }
  });
}
void Window::finishSaveProgress() {
  ++saveProgressGeneration;
  if(saveProgress)saveProgress->close();
  saveProgress.clear();saveProgressLabel.clear();
}
void Window::findUnsavedRecordings() {
  scanUnfinishedRecordings({});
}
void Window::scanUnfinishedRecordings(const QString &folder) {
  const auto roots=folder.isEmpty()?recordingRoots():QStringList{folder};
  auto watcher=new QFutureWatcher<QStringList>(this);
  connect(watcher,&QFutureWatcher<QStringList>::finished,this,[this,watcher]{
    auto files=watcher->result();watcher->deleteLater();
    if(backend.acquisition.active()||connecting||savingSession)files.removeAll(currentFile);
    if(closingCapture)return;
    auto dialog=new QDialog(this);dialog->setAttribute(Qt::WA_DeleteOnClose);dialog->setObjectName("unsavedRecordings");dialog->setWindowTitle("Recordings awaiting CSV export");dialog->resize(620,360);
    auto body=new QVBoxLayout(dialog);
    body->setContentsMargins(16,14,16,14);body->setSpacing(10);
    auto note=new QLabel(files.isEmpty()?"No recordings are awaiting export in the locations checked.":
      "These recordings are in the archive or a previous recording folder. Select a recording to save its CSVs.",dialog);
    note->setWordWrap(true);body->addWidget(note);
    auto list=new QListWidget(dialog);body->addWidget(list,1);
    for(const auto &file:files){auto item=new QListWidgetItem(desktop::sessionDisplayName(file)+" · "+QFileInfo(file).lastModified().toString("dd MMM yyyy HH:mm"),list);item->setData(Qt::UserRole,file);item->setToolTip(file);}
    list->setCurrentRow(0);
    auto buttons=new QDialogButtonBox(dialog);
    auto save=buttons->addButton("Save CSVs",QDialogButtonBox::AcceptRole);save->setEnabled(!files.isEmpty());
    auto browse=buttons->addButton("Browse another folder",QDialogButtonBox::ActionRole);
    desktop::actionIcon(browse,"folder");
    auto later=buttons->addButton("Later",QDialogButtonBox::RejectRole);body->addWidget(buttons);
    connect(browse,&QPushButton::clicked,dialog,[this,dialog]{
      const auto selected=QFileDialog::getExistingDirectory(dialog,"Find unfinished recordings",sessionDir);
      if(!selected.isEmpty()){dialog->close();scanUnfinishedRecordings(selected);}
    });
    connect(save,&QPushButton::clicked,dialog,[this,dialog,list]{if(!list->currentItem()||!unlocked)return;if(backend.acquisition.active()||savingSession||connecting){toast("Finish the active operation before exporting recovered data.");return;}const auto file=list->currentItem()->data(Qt::UserRole).toString();dialog->close();stopAndSave(file,true);});
    connect(later,&QPushButton::clicked,dialog,&QDialog::close);dialog->show();
  });
  watcher->setFuture(QtConcurrent::run([roots]{return desktop::recoverableSessions(roots);}));
}
void Window::stopAndSave(QString recording,bool retry) {
  if(savingSession){toast("Stop & save is already running");return;}
  if(connecting){toast("Wait for connection to finish or cancel it before saving");return;}
  const auto path=!recording.isEmpty()?recording:(backend.acquisition.active()?currentFile:(((page==11||viewingReplayStatistics)&&backend.replaySource&&!currentReplay.isEmpty())?currentReplay:currentFile));
  if(!recording.isEmpty()&&recording!=currentFile&&backend.acquisition.active()){toast("Stop the active capture before exporting another session");return;}
  if(path.isEmpty()||!QFileInfo::exists(path)){toast("No recording to save. The DDC connection must succeed first.");return;}
  const bool wasRecording=backend.acquisition.active();
  automaticHeld=true;configurationRetry.stop();savingSession=true;sessionSaveState=wasRecording?"Stopping capture…":"Preparing CSV export…";
  beginSaveProgress();
  applicationEvent("session_save_requested",path);statusBar()->showMessage("Stopping acquisition and draining pending hardware buffers…");
  auto stopped=new QFutureWatcher<QString>(this);
  connect(stopped,&QFutureWatcher<QString>::finished,this,[this,stopped,path,retry,wasRecording]{const auto error=stopped->result();stopped->deleteLater();
    if(path==activeRun.path)finishCaptureReservation();
    if(!error.isEmpty()){disconnectAfterSave=false;savingSession=false;pendingCsvRetry=path;sessionSaveState="Save failed";finishSaveProgress();toast(error);refreshOperatorState();return;}
    finishSaveProgress();
    sessionSaveState="Recording archived";
    const auto dir=settings.value("exportFolder",desktop::defaultExportDirectory()).toString().trimmed();
    const auto name=settings.value("nextRunName","Run").toString().trimmed();
    if(desktop::captureExportDirectory(path).isEmpty()&&
       (dir.isEmpty()||!desktop::validateRunName(name).isEmpty())&&!chooseSaveDestination()){
      savingSession=false;
      if(disconnectAfterSave){disconnectAfterSave=false;backend.acquisition.stop();applicationEvent("devices_disconnected");}
      sessionSaveState="Recording retained — CSV save cancelled";toast(sessionSaveState);refreshOperatorState();return;
    }
    exportFinalizedSession(path,retry||wasRecording);
  });
  stopped->setFuture(QtConcurrent::run([this,wasRecording]{try{if(wasRecording)backend.acquisition.stopRecording();return QString();}catch(const std::exception &e){return QString::fromUtf8(e.what());}}));refreshOperatorState();
}
void Window::exportFinalizedSession(const QString &path,bool retry) {
  auto dir=settings.value("exportFolder",desktop::defaultExportDirectory()).toString().trimmed();
  auto name=settings.value("nextRunName","Run").toString().trimmed();
  auto options=desktop::csvOptions(settings);
  QFile marker(path+".session.json");
  if(marker.open(QIODevice::ReadOnly)) {
    const auto saved=QJsonDocument::fromJson(marker.readAll()).object();
    if(retry||!saved.contains("run_name")) {
      dir=saved.value("export_directory").toString(dir);
      name=saved.value("run_name").toString(saved.value("requested_run_name").toString(name));
    }
    if(!saved.contains("run_name")&&saved.contains("requested_csv_layout")) {
      options.layout=saved["requested_csv_layout"]=="legacy42"?aero::CsvLayout::Legacy42:aero::CsvLayout::Compact11;
      options.radix=static_cast<aero::NumericRadix>(saved["requested_csv_radix"].toInt(16));
    }
  }
  const auto intent=retry?desktop::SessionExportIntent::Retry:desktop::SessionExportIntent::SelectedFormat;
  const auto target=desktop::sessionExportTarget(path,dir,name,options,intent);
  const auto outputs=target.name+"_EXT.csv\n"+target.name+"_INT.csv";
  if(target.descriptor!=path+".session.json" && QMessageBox::question(this,"Save another CSV format",outputs+"\n\nFolder: "+target.directory+"\nExisting CSVs will be kept.",QMessageBox::Save|QMessageBox::Cancel,QMessageBox::Save)!=QMessageBox::Save){
    savingSession=false;sessionSaveState="Recording retained";refreshOperatorState();return;
  }
  sessionSaveState="Writing CSVs…";statusBar()->showMessage(outputs.simplified());beginSaveProgress();if(csvFolderEdit)csvFolderEdit->setEnabled(false);if(runNameEdit)runNameEdit->setEnabled(false);
  auto watcher=new QFutureWatcher<desktop::SessionSaveResult>(this);
  connect(watcher,&QFutureWatcher<desktop::SessionSaveResult>::finished,this,[this,watcher,path,dir=target.directory]{const auto result=watcher->result();savingSession=false;finishSaveProgress();
    if(!result.error.isEmpty())pendingCsvRetry=path;
    else if(pendingCsvRetry==path)pendingCsvRetry.clear();
    sessionSaveState=result.error.isEmpty()?(result.incomplete?"Incomplete · CSVs saved":"Complete"):"Save failed";
    if(csvFolderEdit)csvFolderEdit->setEnabled(true);if(runNameEdit)runNameEdit->setEnabled(true);
    toast(result.error.isEmpty()?QString("%1%2 saved: %3 Internal, %4 External records. Output: %5. Raw recording retained.%6")
      .arg(result.incomplete?"INCOMPLETE / recovered: ":"").arg(result.runName).arg(result.internal).arg(result.external).arg(dir).arg(!result.internal||!result.external?" Empty channels have header-only CSVs.":""):result.error+" — recording retained; retry save.");
    if(disconnectAfterSave){disconnectAfterSave=false;backend.acquisition.stop();applicationEvent("devices_disconnected");}
    refreshOperatorState();watcher->deleteLater();
  });
  const auto generation=saveProgressGeneration;
  const auto progress=[this,generation](desktop::SessionSavePhase phase){QMetaObject::invokeMethod(this,[this,generation,phase]{if(!savingSession||saveProgressGeneration!=generation)return;sessionSaveState=phase==desktop::SessionSavePhase::Writing?"Writing CSVs…":"Verifying files…";if(saveProgressLabel)saveProgressLabel->setText(sessionSaveState);statusBar()->showMessage(sessionSaveState);},Qt::QueuedConnection);};
  watcher->setFuture(QtConcurrent::run([path,dir,name,options,intent,target,progress]{try{return desktop::exportSession(path,dir,{},name,options,intent,progress,target.name);}catch(const std::exception &e){desktop::SessionSaveResult r;r.error=QString::fromUtf8(e.what());return r;}}));refreshOperatorState();
}
const aero::Record *Window::selectedMonitorRecord() const {
  if(page==4&&rtGrouped&&monitorWorkspace&&monitorWorkspace->isVisible()) {
    const auto c=settings.value("activeMonitorChannel",0).toInt()==1?1:0;
    if(auto tree=rtViews[c]){const auto index=tree->currentIndex();if(index.isValid()&&!tree->isRowHidden(index.row(),index.parent()))return rtModels[c].recordFor(index);}
    return nullptr;
  }
  if(!monitor)return nullptr;
  const auto *source=dynamic_cast<const RecordModel *>(monitor->model());
  return source?source->at(monitor->currentIndex().row()):nullptr;
}
void Window::buildMonitorPanes(QTableView *original) {
  tabMonitor=original;
  auto container=original->parentWidget();auto layout=qobject_cast<QVBoxLayout *>(container->layout());
  monitorWorkspace=new QMdiArea(container);monitorWorkspace->setObjectName("monitorWorkspace");monitorWorkspace->setBackground(QColor("#f3f7fb"));monitorWorkspace->setMinimumHeight(280);auto workspacePalette=monitorWorkspace->palette();workspacePalette.setColor(QPalette::Highlight,QColor("#eaf5f0"));workspacePalette.setColor(QPalette::HighlightedText,QColor("#142d3a"));workspacePalette.setColor(QPalette::WindowText,QColor("#142d3a"));monitorWorkspace->setPalette(workspacePalette);
  layout->insertWidget(layout->indexOf(original),monitorWorkspace,1);
  const auto rowMode=settings.value("monitorRowMode","statistics").toString();
  rtGrouped=rowMode!="raw";rtStatistics=rowMode!="rt";
  auto grouping=new QComboBox;
  grouping->setObjectName("monitorRowMode");
  grouping->setAccessibleName("Live monitor row grouping");
  grouping->addItem(desktop::operatorIcon("chart"),"RT statistics");
  grouping->addItem(desktop::operatorIcon("mapping"),"Message routes");
  grouping->addItem(desktop::operatorIcon("columns"),"Chronological records");
  grouping->setCurrentIndex(rtGrouped?(rtStatistics?0:1):2);
  auto matrixToggle=new QPushButton("RT Matrix");matrixToggle->setObjectName("monitorRtMatrixToggle");matrixToggle->setCheckable(true);desktop::actionIcon(matrixToggle,"grid");
  auto pause=new QPushButton("Pause");pause->setObjectName("pauseRtDisplay");desktop::actionIcon(pause,"pause");
  auto bar=container->findChild<QWidget *>("actionBar");
  auto rowTools=bar ? qobject_cast<QHBoxLayout *>(bar->layout()) : nullptr;
  if(!rowTools){rowTools=new QHBoxLayout;layout->insertLayout(layout->indexOf(monitorWorkspace),rowTools);}
  rowTools->addWidget(grouping);rowTools->addWidget(matrixToggle);rowTools->addWidget(pause);rowTools->addStretch(1);
  if(recordButton)rowTools->addWidget(recordButton);

  auto matrixPanel=new QFrame(container);
  matrixPanel->setObjectName("monitorRtMatrixPanel");
  matrixPanel->setProperty("card",true);
  auto matrixOuter=new QVBoxLayout(matrixPanel);
  matrixOuter->setContentsMargins(12,10,12,10);matrixOuter->setSpacing(8);
  auto matrixHead=new QHBoxLayout;
  auto matrixTitle=new QLabel("Live RT 00–31 Matrix (click any terminal to filter Monitor)",matrixPanel);
  matrixTitle->setProperty("heading",true);
  auto matrixCh=new QComboBox(matrixPanel);matrixCh->addItems({"External / CH1","Internal / CH2"});
  matrixCh->setCurrentIndex(settings.value("activeMonitorChannel",0).toInt()==1?1:0);
  matrixHead->addWidget(matrixTitle,1);matrixHead->addWidget(matrixCh);
  matrixOuter->addLayout(matrixHead);
  auto matrixGrid=new QGridLayout;matrixGrid->setSpacing(6);
  std::array<QPushButton *,32> rtTiles{};
  for(int r=0;r<32;++r) {
    auto tile=new QPushButton(QString("RT %1\n—").arg(r,2,10,QChar('0')),matrixPanel);
    tile->setMinimumHeight(46);
    tile->setProperty("rtNumber",r);
    tile->setStyleSheet("text-align:left;padding:6px 8px;border:1px solid #d4e0e9;border-radius:6px;background:#f8fbfd;");
    rtTiles[r]=tile;
    matrixGrid->addWidget(tile,r/8,r%8);
  }
  matrixOuter->addLayout(matrixGrid,1);
  matrixPanel->hide();
  layout->insertWidget(layout->indexOf(monitorWorkspace),matrixPanel,1);

  const auto refreshMatrix=[this,matrixPanel,matrixCh,rtTiles] {
    if(!matrixPanel->isVisible()) return;
    const int ch=matrixCh->currentIndex();
    const auto frame=displayedRtFrame;
    for(int r=0;r<32;++r) {
      std::uint64_t n=0;
      if(frame && ch>=0 && ch<2) {
        const auto it=frame->channels[ch].find(unsigned(r));
        if(it!=frame->channels[ch].end()) n=it->second.buses[0].count+it->second.buses[1].count;
      }
      const bool active=n>0;
      rtTiles[r]->setText(QString("RT %1\n%2 msg").arg(r,2,10,QChar('0')).arg(n));
      rtTiles[r]->setStyleSheet(active
        ? "text-align:left;padding:6px 8px;border:1px solid #8ac7a6;border-radius:6px;background:#e6f4ed;color:#12593a;font-weight:600;"
        : "text-align:left;padding:6px 8px;border:1px solid #dbe5ed;border-radius:6px;background:#f8fbfd;color:#62788a;");
    }
  };
  connect(matrixCh,&QComboBox::currentIndexChanged,matrixPanel,[refreshMatrix](int){refreshMatrix();});
  connect(&tick,&QTimer::timeout,matrixPanel,refreshMatrix);
  connect(matrixToggle,&QPushButton::toggled,container,[this,matrixPanel,refreshMatrix](bool on){
    const bool windows=settings.value("monitorLayout","windows").toString()!="tabs";
    matrixPanel->setVisible(on);
    if(monitorWorkspace) monitorWorkspace->setVisible(!on && windows);
    if(tabMonitor) tabMonitor->setVisible(!on && !windows);
    if(on) refreshMatrix();
  });
  for(int r=0;r<32;++r) {
    connect(rtTiles[r],&QPushButton::clicked,container,[this,matrixToggle,r,original]{
      matrixToggle->setChecked(false);
      model.rtFilter=r;model.refresh();
      for(int c=0;c<2;++c){paneModels[c].rtFilter=r;settings.setValue(QString("pane%1Rt").arg(c),r);}
      if(auto rtCombo=content->findChild<QComboBox *>("rtFilter")) rtCombo->setCurrentIndex(r+1);
      refreshMonitorPanes();
    });
  }

  connect(grouping,&QComboBox::currentIndexChanged,container,[this,pause,matrixToggle](int mode){
    if(matrixToggle->isChecked()) matrixToggle->setChecked(false);
    if(viewingReplayStatistics&&mode==2){viewingReplayStatistics=false;navigate(11);return;}
    rtGrouped=mode!=2;rtStatistics=mode==0;settings.setValue("monitorRowMode",mode==0?"statistics":mode==1?"rt":"raw");pause->setEnabled(rtGrouped);refreshMonitorPanes();});
  connect(pause,&QPushButton::clicked,container,[this,pause]{rtDisplayPaused=!rtDisplayPaused;pause->setText(rtDisplayPaused?"Resume":"Pause");desktop::actionIcon(pause,rtDisplayPaused?"play":"pause");refreshRtMonitor();refreshOperatorState();});
  pause->setEnabled(rtGrouped);
  if(replayRtFrame){auto source=new QPushButton(viewingReplayStatistics?"Return to live monitor":"Recorded session RT statistics");source->setObjectName("monitorStatisticsSource");rowTools->addWidget(source);
    connect(source,&QPushButton::clicked,container,[this]{viewingReplayStatistics=!viewingReplayStatistics;rtDisplayPaused=false;settings.setValue("monitorRowMode","statistics");settings.setValue("monitorLayout","windows");navigate(4);});}
  for(const auto channel:{0,1}) {
    auto &source=paneModels[channel];source.channelFilter=channel+1;source.sharedSource=&model;source.refresh();
    if(!paneSelection[channel])paneSelection[channel]=settings.value(QString("pane%1Selection").arg(channel)).toULongLong();
    source.busFilter=settings.value(QString("pane%1Bus").arg(channel)).toString();source.rtFilter=settings.value(QString("pane%1Rt").arg(channel),-1).toInt();source.search=settings.value(QString("pane%1Search").arg(channel)).toString();
    auto panel=new QFrame;panel->setProperty("channelRole",channel?"internal":"external");auto body=new QVBoxLayout(panel);body->setContentsMargins(10,8,10,8);body->setSpacing(6);
    auto tools=new QHBoxLayout;tools->setSpacing(6);auto count=new QLabel;count->setObjectName(QString("paneCount%1").arg(channel));count->setWordWrap(true);count->setMinimumWidth(80);paneCounts[channel]=count;body->addWidget(count);
    auto bus=new QComboBox;bus->setObjectName(QString("pane%1BusFilter").arg(channel));bus->addItems({"All buses","Bus A","Bus B"});bus->setCurrentIndex(source.busFilter=="A"?1:source.busFilter=="B"?2:0);bus->setAccessibleName(channel?"Internal bus filter":"External bus filter");
    auto rt=new QComboBox;rt->addItem("All RTs");for(int n=0;n<32;++n)rt->addItem("RT "+QString::number(n));rt->setCurrentIndex(source.rtFilter+1);rt->setAccessibleName("RT filter");
    auto search=new QLineEdit(source.search);search->setPlaceholderText("Hex search");search->addAction(desktop::operatorIcon("search"),QLineEdit::LeadingPosition);search->setMaximumWidth(180);search->setMinimumWidth(65);search->setAccessibleName("Hex word filter");
    auto columns=new QPushButton("Raw columns");columns->setProperty("rawColumnsOnly",true);columns->setEnabled(!rtGrouped);tools->addWidget(bus);tools->addWidget(rt);tools->addWidget(search,1);tools->addWidget(columns);body->addLayout(tools);
    auto view=new QTableView(panel);paneViews[channel]=view;view->setObjectName(channel?"internalMonitor":"externalMonitor");view->setAccessibleName(channel?"Internal traffic":"External traffic");view->setModel(&source);view->setSelectionBehavior(QAbstractItemView::SelectRows);view->setSelectionMode(QAbstractItemView::SingleSelection);view->setAlternatingRowColors(true);view->setEditTriggers(QAbstractItemView::NoEditTriggers);view->verticalHeader()->hide();view->setMinimumHeight(90);view->verticalHeader()->setDefaultSectionSize(settings.value("dense",false).toBool()?26:32);body->addWidget(view,1);
    auto rtPanel=new QWidget(panel);Ui::RtChannelBody rtForm;rtForm.setupUi(rtPanel);body->addWidget(rtPanel,1);rtViews[channel]=rtForm.rtTree;
    if(rtForm.infoIcon){
      auto infoPm=QIcon(":/icons/info.svg").pixmap(QSize(16,16),devicePixelRatioF());
      QPainter p(&infoPm);p.setCompositionMode(QPainter::CompositionMode_SourceIn);p.fillRect(infoPm.rect(),QColor("#16804a"));p.end();
      rtForm.infoIcon->setPixmap(infoPm);
    }
    auto rtEmpty=new desktop::TableNotice(rtForm.rtTree,"database",48);
    rtEmpty->setObjectName(QString("rtEmptyNotice%1").arg(channel));
    const auto refreshRtEmpty=[this,rtEmpty,channel]{
      const bool empty=!rtViews[channel] || rtModels[channel].rowCount()==0;
      rtEmpty->showState(empty,{},"Waiting for capture data...");
    };
    connect(&rtModels[channel],&QAbstractItemModel::modelReset,rtEmpty,refreshRtEmpty);
    connect(&rtModels[channel],&QAbstractItemModel::rowsInserted,rtEmpty,refreshRtEmpty);
    connect(&rtModels[channel],&QAbstractItemModel::rowsRemoved,rtEmpty,refreshRtEmpty);
    connect(&tick,&QTimer::timeout,rtEmpty,refreshRtEmpty);
    refreshRtEmpty();
    rtForm.rtTree->setObjectName(channel?"internalRtMonitor":"externalRtMonitor");rtForm.rtTree->setAccessibleName(channel?"Internal RT activity":"External RT activity");rtForm.rtTree->setModel(&rtModels[channel]);rtForm.rtTree->setMinimumHeight(90);
    rtForm.rtTree->header()->setSectionResizeMode(QHeaderView::Interactive);rtForm.rtTree->setIndentation(14);
    rtForm.rtTree->setHorizontalScrollMode(QAbstractItemView::ScrollPerItem);
    {
      class PhaseSizer final : public QObject {
      public:
        QTreeView *tree;
        explicit PhaseSizer(QTreeView *t) : QObject(t), tree(t) { t->viewport()->installEventFilter(this); }
        void apply() const {
          if (!tree->model() || tree->model()->columnCount() != 10) return;
          const int w = tree->viewport()->width();
          if (w < 100) return;
          const int p1[5]{18, 10, 24, 24, 24};
          const int p2[5]{20, 20, 20, 20, 20};
          int used1 = 0, used2 = 0;
          for (int i = 0; i < 4; ++i) { const int cw = w * p1[i] / 100; tree->setColumnWidth(i, cw); used1 += cw; }
          tree->setColumnWidth(4, w - used1);
          for (int i = 0; i < 4; ++i) { const int cw = w * p2[i] / 100; tree->setColumnWidth(5 + i, cw); used2 += cw; }
          tree->setColumnWidth(9, w - used2);
        }
        bool eventFilter(QObject *, QEvent *e) override {
          if (e->type() == QEvent::Resize || e->type() == QEvent::Show) apply();
          return false;
        }
      };
      new PhaseSizer(rtForm.rtTree);
    }
    connect(rtForm.rtTree->selectionModel(),&QItemSelectionModel::currentChanged,panel,[this,channel](const QModelIndex &i){if(const auto record=rtModels[channel].recordFor(i)){settings.setValue("activeMonitorChannel",channel);backend.selected=*record;selectedMonitorId=record->id;refreshOperatorState();}});
    connect(rtForm.rtTree,&QTreeView::clicked,panel,[this,channel](const QModelIndex &i){if(const auto record=rtModels[channel].recordFor(i)){settings.setValue("activeMonitorChannel",channel);backend.selected=*record;selectedMonitorId=record->id;refreshOperatorState();}});
      connect(rtForm.rtTree,&QTreeView::doubleClicked,panel,[this,channel](const QModelIndex &i){if(const auto record=rtModels[channel].recordFor(i)){settings.setValue("activeMonitorChannel",channel);backend.selected=*record;openRecordDetailsDialog(*record);}});
    const QList<int> widths{42,145,65,38,36,36,72,42,220,80,70};
    auto menu=new QMenu(columns);columns->setMenu(menu);
    for(int i=0;i<source.columnCount();++i){const auto key=QString("pane%1Column%2").arg(channel).arg(i);view->setColumnWidth(i,i<widths.size()?widths[i]:100);view->setColumnHidden(i,!settings.value(key,i<11&&i!=2&&i!=7&&i!=9).toBool());auto action=menu->addAction(source.headerData(i,Qt::Horizontal,Qt::DisplayRole).toString());action->setCheckable(true);action->setChecked(!view->isColumnHidden(i));connect(action,&QAction::toggled,view,[this,view,key,i](bool on){view->setColumnHidden(i,!on);settings.setValue(key,on);});}
    view->horizontalHeader()->setSectionResizeMode(8,QHeaderView::Stretch);
    connect(bus,&QComboBox::currentIndexChanged,panel,[this,channel](int i){paneModels[channel].busFilter=i==1?"A":i==2?"B":"";settings.setValue(QString("pane%1Bus").arg(channel),paneModels[channel].busFilter);refreshMonitorPanes();});
    connect(rt,&QComboBox::currentIndexChanged,panel,[this,channel](int i){paneModels[channel].rtFilter=i-1;settings.setValue(QString("pane%1Rt").arg(channel),i-1);refreshMonitorPanes();});
    connect(search,&QLineEdit::textChanged,panel,[this,channel](const QString &v){paneModels[channel].search=v;settings.setValue(QString("pane%1Search").arg(channel),v);refreshMonitorPanes();});
    connect(view->selectionModel(),&QItemSelectionModel::currentChanged,panel,[this,view,channel](const QModelIndex &i){
      if(const auto r=paneModels[channel].at(i.row())){monitor=view;paneSelection[channel]=r->id;paneColumns[channel]=i.column();backend.selected=*r;selectedMonitorId=r->id;selectedMonitorColumn=i.column();settings.setValue("activeMonitorChannel",channel);refreshOperatorState();}});
    connect(view,&QTableView::clicked,panel,[this,view,channel](const QModelIndex &i){if(const auto r=paneModels[channel].at(i.row())){monitor=view;backend.selected=*r;selectedMonitorId=r->id;selectedMonitorColumn=i.column();settings.setValue("activeMonitorChannel",channel);refreshOperatorState();}});
      connect(view,&QTableView::doubleClicked,panel,[this,view](const QModelIndex &i){monitor=view;if(i.column()>=17)plotMonitorSelection();else if(const auto record=selectedMonitorRecord()){backend.selected=*record;openRecordDetailsDialog(*record);}});
    auto window=monitorWorkspace->addSubWindow(panel,Qt::SubWindow|Qt::CustomizeWindowHint|Qt::WindowTitleHint|Qt::WindowMinMaxButtonsHint);
    // Child windows stay inside the workspace; neither window can stop capture.
    channelWindows[channel]=window;window->setWindowIcon(desktop::operatorIcon("device"));window->setWindowTitle(viewingReplayStatistics?QString("%1 / Recorded Channel %2").arg(channel?"Internal":"External").arg(channel+1):QString("%1 / Channel %2").arg(channel?"Internal":"External").arg(channel+1));window->setMinimumSize(320,220);window->show();
  }
  connect(monitorWorkspace,&QMdiArea::subWindowActivated,this,[this](QMdiSubWindow *w){for(int c=0;c<2;++c)if(w==channelWindows[c]){monitor=paneViews[c];settings.setValue("activeMonitorChannel",c);}});
  applyMonitorLayout();refreshMonitorPanes();
  QTimer::singleShot(0,monitorWorkspace,[this]{
    if(!monitorWorkspace)return;const auto size=monitorWorkspace->viewport()->size();
    for(int c=0;c<2;++c)if(auto w=channelWindows[c]) {
      const auto key=QString("monitorWindow%1").arg(c);auto rect=settings.value(key).toRect();
      if(!rect.isValid())rect=QRect(c*(size.width()/2),0,qMax(320,size.width()/2),qMax(240,size.height()));
      rect.setWidth(qMin(rect.width(),qMax(320,size.width())));rect.setHeight(qMin(rect.height(),qMax(220,size.height())));rect.moveLeft(qBound(0,rect.left(),qMax(0,size.width()-rect.width())));rect.moveTop(qBound(0,rect.top(),qMax(0,size.height()-rect.height())));w->setGeometry(rect);
      auto header=paneViews[c]->horizontalHeader();header->restoreState(settings.value(QString("pane%1Header").arg(c)).toByteArray());
      if(!settings.value("autoscroll",true).toBool())paneViews[c]->verticalScrollBar()->setValue(settings.value(QString("pane%1Scroll").arg(c)).toInt());
    }
  });
}
void Window::persistMonitorWorkspace() {
  for(int c=0;c<2;++c)if(auto w=channelWindows[c]){settings.setValue(QString("monitorWindow%1").arg(c),w->isMaximized()?w->normalGeometry():w->geometry());settings.setValue(QString("pane%1Header").arg(c),paneViews[c]->horizontalHeader()->saveState());settings.setValue(QString("pane%1Selection").arg(c),QVariant::fromValue<qulonglong>(paneSelection[c]));settings.setValue(QString("pane%1Scroll").arg(c),paneViews[c]->verticalScrollBar()->value());}
  if(tabMonitor)settings.setValue("monitorHeader",tabMonitor->horizontalHeader()->saveState());
}
void Window::applyMonitorLayout() {
  const bool windows=settings.value("monitorLayout","windows").toString()!="tabs";
  monitorWorkspace->setVisible(windows);tabMonitor->setVisible(!windows);deviceTabs->setVisible(!windows);
  if(auto readiness=content->findChild<QWidget *>("deviceReadiness"))readiness->setVisible(!windows);
  for(const auto &name:{"allBusButton","busAButton","busBButton","rtFilter","hexSearch","columnsButton"})if(auto w=content->findChild<QWidget *>(name))w->setVisible(!windows);
  monitor=windows?paneViews[settings.value("activeMonitorChannel",0).toInt()==1?1:0]:tabMonitor;
  if(auto grouping=content->findChild<QComboBox *>("monitorRowMode")){QSignalBlocker block(grouping);grouping->setEnabled(windows);grouping->setCurrentIndex(windows&&rtGrouped?(rtStatistics?0:1):2);}
  if(auto pause=content->findChild<QPushButton *>("pauseRtDisplay"))pause->setEnabled(windows&&rtGrouped);
  refreshOperatorState();
}
void Window::refreshMonitorPanes(bool incremental) {
  refreshRtMonitor();
  for(int c=0;c<2;++c)if(auto view=paneViews[c]) {
    QSignalBlocker selectionGuard(view->selectionModel());
    auto &source=paneModels[c];if(incremental)source.syncAppend();else source.refresh();
    for(int i=0;i<source.rowCount();++i)if(source.at(i)->id==paneSelection[c]){view->selectionModel()->setCurrentIndex(source.index(i,paneColumns[c]),QItemSelectionModel::ClearAndSelect|QItemSelectionModel::Rows);break;}
    if(settings.value("autoscroll",true).toBool())view->scrollToBottom();
    const auto m=backend.acquisition.metrics(false);const auto count=m.sourceCounts[c*2]+m.sourceCounts[c*2+1];
    if(paneCounts[c]) {
      const auto phase=m.devices[c].phase;
      const QString state=phase==aero::DevicePhase::Monitoring?(count?"Receiving":"Monitoring / no traffic"):phase==aero::DevicePhase::Simulating?"Simulation":phase==aero::DevicePhase::Failed?"Connection failed":phase==aero::DevicePhase::Disabled?"Disabled":phase==aero::DevicePhase::Checking?"Checking":phase==aero::DevicePhase::Ready?"Connected · waiting for Start recording":m.devices[c].message.empty()?QString("Stopped"):QString::fromStdString(m.devices[c].message);
      paneCounts[c]->setText(QString("%1 · CH%2 / logical %3 · %4\n%5 recorded · %6 shown").arg(c?"Internal":"External").arg(c+1).arg(backend.captureConfig.logicalDevices[c]).arg(state).arg(count).arg(source.rowCount()));
      if(rtGrouped)paneCounts[c]->setText(rtMonitorSummary(c,state));
      paneCounts[c]->setToolTip(QString::fromStdString(m.devices[c].message)+"\nTotal commands counts each recorded message once. RT-to-RT participates in both RT rows; display filters and pause never change acquisition counts.");
    }
  }
}
void Window::refreshRtMonitor() {
  for(auto button:content->findChildren<QPushButton *>())if(button->property("rawColumnsOnly").toBool())button->setEnabled(!rtGrouped);
  if(!rtDisplayPaused){
    displayedRtFrame=viewingReplayStatistics?replayRtFrame:backend.acquisition.rtFrame();
    rtFrameScope=viewingReplayStatistics?"Recorded session · full file":"Live acquisition";
    if(!displayedRtFrame){auto fallback=std::make_shared<aero::RtMonitorFrame>();fallback->session=currentFile.toStdString()+"/retained";for(const auto &r:model.records)fallback->consume(r);displayedRtFrame=fallback;rtFrameScope="Retained display records only";}
  }
  for(int c=0;c<2;++c)if(auto tree=rtViews[c]) {
    if(auto panel=tree->parentWidget())panel->setVisible(rtGrouped);if(paneViews[c])paneViews[c]->setVisible(!rtGrouped);
    if(!rtGrouped||rtDisplayPaused)continue;
    const auto &filter=paneModels[c];const auto mode=rtStatistics?RtRecordModel::Mode::Statistics:RtRecordModel::Mode::Routes;
    if(rtModels[c].mode()!=mode){rtModels[c].setMode(mode);tree->setProperty("widthsSet",false);}
    if(!displayedRtFrame)continue;rtModels[c].update(*displayedRtFrame,c,filter.busFilter);
    if(!tree->property("widthsSet").toBool()){const int routeWidths[]={110,135,135,85,125,90};
      if(rtStatistics){const int w=qMax(300,tree->viewport()->width());const int p1[5]{18,10,24,24,24},p2[5]{20,20,20,20,20};int u1=0,u2=0;for(int i=0;i<10;++i)tree->setColumnHidden(i,false);for(int i=0;i<4;++i){int cw=w*p1[i]/100;tree->setColumnWidth(i,cw);u1+=cw;}tree->setColumnWidth(4,w-u1);for(int i=0;i<4;++i){int cw=w*p2[i]/100;tree->setColumnWidth(5+i,cw);u2+=cw;}tree->setColumnWidth(9,w-u2);}
      else for(int i=0;i<rtModels[c].columnCount();++i){tree->setColumnHidden(i,false);tree->setColumnWidth(i,routeWidths[i]);}tree->setRootIsDecorated(!rtStatistics);tree->setUniformRowHeights(rtStatistics);tree->setProperty("widthsSet",true);}
    if(!rtStatistics){tree->setColumnHidden(1,filter.busFilter=="B");tree->setColumnHidden(2,filter.busFilter=="A");}
    for(int row=0;row<rtModels[c].rowCount();++row){const auto parent=rtModels[c].index(row,0);const auto rt=parent.data(Qt::UserRole+1).toInt();bool matching=false;
      for(int child=0;child<rtModels[c].rowCount(parent);++child){const auto i=rtModels[c].index(child,0,parent);const auto r=rtModels[c].recordFor(i);const bool visible=r&&(filter.busFilter.isEmpty()||filter.busFilter==(r->bus?"B":"A"))&&(filter.search.isEmpty()||words(*r).contains(filter.search,Qt::CaseInsensitive));tree->setRowHidden(child,parent,!visible);matching|=visible;}
      if(rtStatistics){const auto r=rtModels[c].recordFor(parent);matching=r&&(filter.busFilter.isEmpty()||filter.busFilter==(r->bus?"B":"A"))&&(filter.search.isEmpty()||words(*r).contains(filter.search,Qt::CaseInsensitive));}
      tree->setRowHidden(row,{},(filter.rtFilter>=0&&rt!=filter.rtFilter)||!matching);
    }
    const auto selected=tree->currentIndex();
    if(!selected.isValid()||tree->isRowHidden(selected.row(),selected.parent()))for(int row=0;row<rtModels[c].rowCount();++row)if(!tree->isRowHidden(row,{})){tree->setCurrentIndex(rtModels[c].index(row,0));break;}
  }
}
QString Window::rtMonitorSummary(unsigned channel,const QString &state) const {
  Q_UNUSED(channel);
  Q_UNUSED(state);
  const auto total=displayedRtFrame?displayedRtFrame->totalCommands[channel]:0;
  const auto invalid=displayedRtFrame?displayedRtFrame->invalidCommands[channel]:0;
  return QString("Total commands: %1 · Invalid commands: %2\n%3%4")
    .arg(total).arg(invalid).arg(rtFrameScope).arg(rtDisplayPaused?" · DISPLAY PAUSED":"");
}
