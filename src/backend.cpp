#include "backend.hpp"
#include <QClipboard>
#include <QtConcurrent>
#include <QDesktopServices>
#include <QImageReader>
#include <QFontDatabase>
#include <QMimeData>
#include <QNetworkProxyFactory>
#include <stdexcept>
#if defined(Q_OS_WIN)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

Backend::Backend(QString resourceRoot, QString directory, QObject *parent)
    : QObject(parent), store(directory), root(U::cleanPath(resourceRoot)),
      chat(this), sidebarModel(this) {
  connect(this, &Backend::viewChanged, this, [this] { ++selectionEpoch; });
  connect(this, &Backend::reasoningDetectionChanged, this, &Backend::modelGroupChanged);
  if(!fontFamily().isEmpty()){auto font=QGuiApplication::font();font.setFamily(fontFamily());QGuiApplication::setFont(font);}
  auto accounts=store.data["providers"].toList();
  for(auto &value:accounts){auto p=value.toMap();auto models=p["models"].toList();for(auto &entry:models){auto m=entry.toMap();for(const auto &field:QStringList{"reasoningDetection","reasoningFormatDetection"})if(m[field].toMap()["state"]=="probing")m[field]=QVariantMap{{"state","unknown"}};entry=m;}p["models"]=models;value=p;}
  store.data["providers"]=accounts;
  reasoningQueue.setInterval(500);
  connect(&reasoningQueue,&QTimer::timeout,this,&Backend::drainReasoningDetection);
  initCharacters();
  const auto portraitManifest =
      U::readJson(root + "/app/icons/portraits/manifest.json").toMap();
  welcomePortraitCount = qBound(1, portraitManifest.value("count").toInt(), 99);
  release = root + "/runtime/releases/coding-1.5.2";
  auto active =
      U::readJson(store.directory + "/kernels/active.json", QVariantMap{})
          .toMap();
  auto folder = active["directory"].toString();
  if (QRegularExpression("^(coding|factory)-[\\w.-]+$")
          .match(folder)
          .hasMatch() &&
      QFileInfo(store.directory + "/kernels/" + folder + "/bridge.mjs")
          .isFile()) {
    const auto candidate = store.directory + "/kernels/" + folder;
    auto manifest =
        U::readJson(candidate + "/manifest.json", QVariantMap{}).toMap();
    bool compatible = manifest["projection"].toInt() == 2 &&
                      manifest["engine"] == "full-coding-agent";
    // The adapters belong to this desktop build, even when Pi itself was
    // upgraded separately. Keep web/queue fixes with the application update.
    QStringList adapters{"system-prompt.mjs", "auxiliary-vision.mjs", "generation.mjs", "bridge.mjs", "provider-errors.mjs", "package-install.mjs", "update-engine.mjs", "resources.mjs", "provider-policy.mjs", "chatbox.mjs",
          "skills.mjs", "recent-images.mjs", "background-jobs.mjs", "process-guard.mjs", "tool-permissions.mjs", "session-capabilities.mjs", "markdown-preview.mjs", "tool-visibility.mjs", "network-retry.mjs", "pi-commands.mjs", "umeko-control.mjs", "umeko-documents.mjs", "subagents.mjs", "subagent-sdk.mjs", "subagent-settings.mjs", "input-queue.mjs", "widget-messages.mjs", "rpc-ui.mjs", "umeko-operations.json", "webview-component.mjs", "webview-component.json"};
    QDirIterator docs(root + "/runtime/umeko-docs", QDir::Files, QDirIterator::Subdirectories);
    while (docs.hasNext()) adapters << QDir(root + "/runtime").relativeFilePath(docs.next());
    for (const auto &name : adapters) {
      if (!compatible)
        break;
      QFile source(root + "/runtime/" + name);
      if (!source.open(QIODevice::ReadOnly)) {
        compatible = false;
        break;
      }
      const auto bytes = source.readAll();
      QFile current(candidate + "/" + name);
      if (current.open(QIODevice::ReadOnly) && current.readAll() == bytes)
        continue;
      current.close();
      QDir().mkpath(QFileInfo(candidate + "/" + name).absolutePath());
      QSaveFile destination(candidate + "/" + name);
      compatible = destination.open(QIODevice::WriteOnly) &&
                   destination.write(bytes) == bytes.size() &&
                   destination.commit();
    }
    compatible = compatible && QFileInfo(candidate + "/node_modules/@gotgenes/pi-subagents/package.json").isFile() && QFileInfo(candidate + "/node_modules/marked/package.json").isFile() && QFileInfo(candidate + "/node_modules/@alexlikevibe/pi-bg/package.json").isFile() && QFileInfo(candidate + "/node_modules/shell-quote/package.json").isFile();
    if (compatible)
      release = candidate;
  }
  privateToken = QString::fromLatin1(U::random(40).toBase64(
      QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
  repairSelection();
  view = fresh(store.data["workspace"].toString());
  drafts[view->workspace] = view;
  sessionIndex = store.sessions();
  for (auto v : sessionIndex) {
    auto s = v.toMap();
    if (!s["workspace"].toString().isEmpty())
      ensureProject(s["workspace"].toString());
  }
  providers = new Providers(this);
  dshRuntime = new DshRuntime(this);
  dshSaveTimer.setSingleShot(true);dshSaveTimer.setInterval(150);
  connect(&dshSaveTimer,&QTimer::timeout,this,&Backend::flushDsh);
  management = new PiManagement(this);
  about = new AppAbout(this);
  previewLoader = new SessionPreview(this);
  conversationSearch = new ConversationSearch(this);
  files = new SessionFiles(this);
  documents = new DocumentPreview(this, &store, root);
  children = new Subagents(this);
  desktopExtensions = new DesktopPlugins(this);
  skills = new Skills(this);
  slash = new SlashCommands(this);
  skills->installBundled();
  appearanceSave.setSingleShot(true);
  appearanceSave.setInterval(250);
  connect(&appearanceSave, &QTimer::timeout, this, [this] { store.save(); });
  sidebarRefresh.setSingleShot(true);
  sidebarRefresh.setInterval(0);
  sidebarModel.update(projectRows());
  connect(this, &Backend::sidebarChanged, this, [this] { sidebarModel.update(projectRows()); });
  connect(&sidebarRefresh,&QTimer::timeout,this,[this]{emit sidebarChanged();});
  connect(this, &Backend::chatChanged, this, [this] {
    chat.update(view->messages);
    // Navigation can change the view several times before the next frame.
    // Rebuild the sidebar once for the final state, independently of animation.
    if(!closing && !sidebarRefresh.isActive())sidebarRefresh.start();
  });
  streaming.setSingleShot(true);
  streaming.setInterval(24);
  connect(&streaming, &QTimer::timeout, this, [this] {
    emit chatChanged();
    emit transcriptChanged();
  });
  store.save();
  gatewayStart();
  initUmekoControl();
}
Backend::~Backend() { close(); }
QVariantMap Backend::config() const {
  auto cfg = store.data;
  auto server = cfg["server"].toMap();
  server.remove("keys");
  cfg["server"] = server;
  const auto providers=cfg["providers"].toList();
  // QML reads config repeatedly during layout. Typography-only updates must
  // not re-run model-name/context inference for an unchanged provider list.
  struct ProviderProjection {QVariantList input,output;};
  thread_local ProviderProjection cached;
  auto rows=cached.input==providers?cached.output:providers;
  if(cached.input!=providers) {
    for (auto &v : rows) {
      auto p = v.toMap();
      p.remove("key");
      p.remove("secrets");
      if (!p.contains("hasKey"))
        p["hasKey"] = false;
      QVariantList models;
      for (auto m : p["models"].toList()) {
        try {
          models << U::normalizeModel(m.toMap());
        } catch (...) {
        }
      }
      p["models"] = models;
      v = p;
    }
    cached={providers,rows};
  }
  cfg["providers"] = rows;
  return cfg;
}
QVariantMap Backend::provider(QString id) const {
  for (auto v : store.data["providers"].toList())
    if (v.toMap()["id"] == id)
      return v.toMap();
  return {};
}
QVariantList Backend::modelCatalog() const {
  QVariantList rows;
  for (auto pv : config()["providers"].toList()) {
    auto p = pv.toMap();
    for (auto mv : p["models"].toList()) {
      auto m = mv.toMap();
      rows << QVariantMap{{"id", m["alias"]},
                          {"object", "model"},
                          {"owned_by", p["name"]},
                          {"provider", p["id"]},
                          {"contextWindow", m["contextWindow"]},
                          {"input", m["vision"].toBool()
                                        ? QStringList{"text", "image"}
                                        : QStringList{"text"}}};
    }
  }
  return rows;
}
void Backend::repairSelection() {
  auto current = store.data["selectedProvider"].toString(),
       model = store.data["selectedModel"].toString();
  QVariantList all = modelCatalog();
  for (auto v : all) {
    auto m = v.toMap();
    if (m["provider"] == current && m["id"] == model)
      return;
  }
  if (all.isEmpty()) {
    store.data["selectedProvider"] = "";
    store.data["selectedModel"] = "";
  } else {
    auto m = all.first().toMap();
    store.data["selectedProvider"] = m["provider"];
    store.data["selectedModel"] = m["id"];
  }
}
bool Backend::modelsBusy(QString id) const {
  for (const auto &s : records) {
    if (!s->busy() && !s->subagentsActive) continue;
    if (id.isEmpty() || s->provider == id) return true;
    if (s->provider == U::modelGroupProvider)
      for (const auto &member : store.data["modelGroup"].toMap()["members"].toList())
        if (member.toMap()["provider"] == id) return true;
  }
  return false;
}
QString Backend::agentDir() const {
  auto path = store.data["agent"].toMap()["agentDir"].toString();
  return path.isEmpty() ? QDir::homePath() + "/.pi/agent" : U::cleanPath(path);
}
QString Backend::kernelVersion() const {
  return U::readJson(release + "/manifest.json", QVariantMap{})
      .toMap()
      .value("version", "1.5.2")
      .toString();
}
void Backend::notify() {
  repairSelection();
  if (repairModelGroupSelection(view)) {
    indexSession(view);
    saveSessions();
    emit reasoningChanged();
    emit contextUsageChanged();
  }
  store.save();
  configureGateway();
  emit modelGroupChanged();
  emit changed();
  emit chatChanged();
  emit proxyKeysChanged();
}
bool Backend::saveSidebarLayout(int width, bool collapse) {
  auto ui = store.data["ui"].toMap();
  ui["sidebarWidth"] = qBound(200, width, 480);
  ui["sidebarCollapsed"] = collapse;
  auto before = store.data["ui"];
  store.data["ui"] = ui;
  if (!store.save()) {
    store.data["ui"] = before;
    emit toast("侧栏布局保存失败");
    return false;
  }
  emit layoutChanged();
  return true;
}
void Backend::saveViewport(int index, double offset, bool follow) {
  if(switchingView)return;
  view->scrollIndex = index;
  view->scrollY = qMax(0., offset);
  view->followTail = follow;
}
void Backend::setConversationVisible(bool visible) {
  chatVisible = visible;
  if (visible) {
    markRead(view);
    emit sidebarChanged();
  }
}
void Backend::setTheme(QString theme) {
  QVariantMap custom;
  for (auto value : customThemes())
    if (value.toMap()["id"] == theme)
      custom = value.toMap();
  if (!QStringList{"white", "light", "dark", "yanami"}.contains(theme) &&
      custom.isEmpty())
    return;
  store.data["theme"] = theme;
  store.data["dark"] =
      (custom.isEmpty() ? theme : custom["base"].toString()) == "dark";
  store.save();
  emit changed();
}
void Backend::copy(QString value) {
  QGuiApplication::clipboard()->setText(value);
  emit toast("已复制到剪贴板");
}
QVariantMap Backend::metadata(QString id) const {
  return store.data["sessionMeta"].toMap()[id].toMap();
}
void Backend::setMetadata(QString id, QVariantMap values) {
  auto all = store.data["sessionMeta"].toMap();
  const auto previous=all.value(id).toMap();
  auto old = previous;
  for (auto it = values.begin(); it != values.end(); ++it)
    old[it.key()] = it.value();
  if(old==previous)return;
  all[id] = old;
  store.data["sessionMeta"] = all;
  if(!switchingView)store.save();
}
QVariantMap Backend::ensureProject(QString path, bool reopen) {
  path = U::cleanPath(path);
  auto key = path;
#ifdef Q_OS_WIN
  key = key.toLower();
#endif
  auto id = U::sha(key.toUtf8()).left(16);
  auto removed = store.data["removedProjects"].toList();
  if (removed.contains(id)) {
    if (!reopen)
      return {};
    removed.removeAll(id);
    store.data["removedProjects"] = removed;
  }
  auto projects = store.data["projects"].toList();
  for (auto v : projects)
    if (v.toMap()["id"] == id)
      return v.toMap();
  QVariantMap p{
      {"id", id}, {"name", QFileInfo(path).fileName()}, {"path", path}};
  projects << p;
  store.data["projects"] = projects;
  return p;
}
QVariantList Backend::projectRows() const {
  QVariantList rows;QSet<QString> grouped;
  auto projects=store.data["projects"].toList();auto sessions=sessionIndex;
  const auto key=[](QString path){if(path.isEmpty())return QString();auto result=U::cleanPath(path);
#ifdef Q_OS_WIN
    result=result.toLower();
#endif
    return result;
  };
  const auto meta=store.data["sessionMeta"].toMap();QHash<QString,QVariantMap> byWorkspace;QHash<QString,QString> paths;QHash<QString,bool> archivedState;
  for(const auto &value:projects)byWorkspace[key(value.toMap()["path"].toString())]=value.toMap();
  for(const auto &value:sessions){const auto session=value.toMap();const auto id=session["id"].toString(),path=key(session["workspace"].toString());paths[id]=path;
    const bool removed=!path.isEmpty()&&store.data["removedProjects"].toList().contains(U::sha(path.toUtf8()).left(16));
    archivedState[id]=meta.value(id).toMap()["archived"].toBool()||byWorkspace.value(path)["archived"].toBool()||removed;
  }
  std::stable_sort(projects.begin(),projects.end(),[](const auto &a,const auto &b){return a.toMap()["pinned"].toBool()>b.toMap()["pinned"].toBool();});
  std::stable_sort(sessions.begin(),sessions.end(),[&meta](const auto &a,const auto &b){return meta.value(a.toMap()["id"].toString()).toMap()["pinned"].toBool()>meta.value(b.toMap()["id"].toString()).toMap()["pinned"].toBool();});
  const auto rowFor=[this,&meta,&archivedState,&paths,&byWorkspace](QVariantMap session){
    const auto id=session["id"].toString();const auto saved=meta.value(id).toMap();
    session.insert({{"kind","session"},{"selected",view->id==id},{"pinned",saved["pinned"]},{"archived",archivedState.value(id)},
      {"projectId",byWorkspace.value(paths.value(id))["id"]},{"running",false},{"loading",false},{"waiting",false},{"busy",files&&files->pending.contains(id)},{"unread",saved["unread"]},{"outcome",saved["lastTurn"].toMap()["state"]}});
    for(const auto &live:records)if(live->id==id){const auto outcome=sessionTurnStatus(live)["state"];session.insert({{"outcome",outcome},{"running",live->phase=="running"||outcome=="running"||outcome=="stopping"},{"loading",live->phase=="loading"||live->phase=="working"},{"waiting",!live->approval.isEmpty()},{"busy",live->busy()||live->subagentsActive||files&&files->pending.contains(id)}});}
    return session;
  };
  for(const auto &value:projects){auto project=value.toMap();if(project["archived"].toBool()&&!archived)continue;QVariantList children;
    const auto path=key(project["path"].toString());for(const auto &entry:sessions){const auto session=entry.toMap();const auto id=session["id"].toString();if(paths.value(id)==path&&archivedState.value(id)==archived)children<<entry;}
    if(archived&&children.isEmpty()&&!project["archived"].toBool())continue;
    project.insert({{"kind","project"},{"title",project["name"]},{"collapsed",collapsed.contains(project["id"].toString())},{"selected",project["id"]==store.data["activeProject"]}});rows<<project;
    for(const auto &entry:children){const auto session=entry.toMap();grouped.insert(session["id"].toString());if(!project["collapsed"].toBool())rows<<rowFor(session);}
  }
  QVariantList ungrouped;for(const auto &value:sessions){const auto session=value.toMap();const auto id=session["id"].toString();if(!grouped.contains(id)&&archivedState.value(id)==archived)ungrouped<<rowFor(session);}
  if(!ungrouped.isEmpty()){rows<<QVariantMap{{"id","ungrouped"},{"kind","label"},{"title",archived?"归档会话":"其他会话"},{"selected",false}};rows.append(ungrouped);}
  return rows;
}
void Backend::setWorkspace(QString url) {
  auto path = U::cleanPath(url);
  if (!QFileInfo(path).isDir()) {
    emit toast("请选择存在的目录");
    return;
  }
  auto p = ensureProject(path, true);
  store.data["workspace"] = path;
  store.data["activeProject"] = p["id"];
  collapsed.remove(p["id"].toString());
  auto draft = drafts.value(path);
  if (!draft || !draft->messages.isEmpty() || draft->busy()) {
    draft = fresh(path);
    drafts[path] = draft;
  }
  activate(draft);
}
void Backend::openChatDirectory() {
  auto path = view->workspace.isEmpty() ? store.data["workspace"].toString()
                                        : view->workspace;
  if (QFileInfo(path).isDir())
    QDesktopServices::openUrl(QUrl::fromLocalFile(path));
  else
    emit toast("当前会话目录不存在");
}
void Backend::openChatboxPath(QString path, bool reveal) {
  QFileInfo file(path);
  if (!file.isAbsolute() || !file.exists()) {
    emit toast("文件已移动或不存在");
    return;
  }
  if (reveal && file.isFile()) {
#if defined(Q_OS_WIN)
    if (!QProcess::startDetached("explorer.exe",
                                 {"/select,", QDir::toNativeSeparators(path)}))
      emit toast("无法打开文件夹");
    return;
#elif defined(Q_OS_MACOS)
    if (!QProcess::startDetached("/usr/bin/open", {"-R", path}))
      emit toast("无法打开文件夹");
    return;
#else
    path = file.absolutePath();
#endif
  }
  if (!QDesktopServices::openUrl(QUrl::fromLocalFile(path)))
    emit toast("无法打开，请检查文件关联");
}
QVariantMap Backend::chatboxFileInfo(QString path) {
  QFileInfo file(path);
  if (!file.isAbsolute() || !file.exists())
    return {};
  QImageReader reader(path);
  const auto kind = file.isDir()       ? "folder"
                    : reader.canRead() ? "image"
                                       : "file";
  const auto items =
      U::mediaView({QVariantMap{{"path", path}, {"kind", kind}}});
  return items.isEmpty() ? QVariantMap{} : items.first().toMap();
}
void Backend::attachChatboxFile(QString path) {
  if (!QFileInfo(path).isAbsolute() || !QFileInfo::exists(path)) {
    emit toast("文件已移动或不存在");
    return;
  }
  addAttachments(QString::fromUtf8(
      QJsonDocument(QJsonArray{QUrl::fromLocalFile(path).toString()})
          .toJson(QJsonDocument::Compact)));
}
void Backend::attachChatboxUrl(QString raw) {
  const auto url = normalizeWebUrl(raw);
  if (url.isEmpty())
    return;
  for (const auto &item : view->attachments)
    if (item.toMap()["path"] == url)
      return;
  if (view->attachments.size() >= 20) {
    emit toast("最多添加 20 个附件");
    return;
  }
  view->attachments << QVariantMap{{"id", U::uuid()}, {"name", QUrl(url).host()},
                                  {"kind", "web"}, {"path", url}, {"url", url}};
  emit attachmentsChanged();
}
void Backend::activateChatWindow() {
  for (auto window : QGuiApplication::topLevelWindows()) {
    if (window->objectName() != "mainWindow")
      continue;
    if (window->visibility() == QWindow::Minimized)
      window->showNormal();
    window->raise();
    window->requestActivate();
#if defined(Q_OS_WIN)
    if (QGuiApplication::platformName() == "windows") {
      const auto handle = reinterpret_cast<HWND>(window->winId());
      BringWindowToTop(handle);
      SetForegroundWindow(handle);
    }
#endif
    return;
  }
}
void Backend::copyChatboxFile(QString path) {
  if (!QFileInfo(path).isAbsolute() || !QFileInfo(path).exists()) {
    emit toast("文件已移动或不存在");
    return;
  }
  auto mime = new QMimeData;
  const auto url = QUrl::fromLocalFile(path);
  mime->setUrls({url});
  mime->setData("application/x-qt-windows-mime;value=\"Preferred DropEffect\"",
                QByteArray::fromHex("01000000"));
  mime->setData("x-special/gnome-copied-files", "copy\n" + url.toEncoded());
  mime->setData("application/x-kde-cutselection", "0");
  QGuiApplication::clipboard()->setMimeData(mime);
  emit toast("文件已复制");
}
void Backend::toggleArchived() {
  archived = !archived;
  emit chatChanged();
}
void Backend::togglePinned(QString kind, QString id) {
  if (kind == "project") {
    auto rows = store.data["projects"].toList();
    for (auto &v : rows) {
      auto p = v.toMap();
      if (p["id"] == id) {
        p["pinned"] = !p["pinned"].toBool();
        v = p;
      }
    }
    store.data["projects"] = rows;
    store.save();
  } else
    setMetadata(id, {{"pinned", !metadata(id)["pinned"].toBool()}});
  emit chatChanged();
}
void Backend::archiveSession(QString id,bool value){
  if(files->pending.contains(id))return;
  auto all=store.data["sessionMeta"].toMap(),meta=all.value(id).toMap();meta["archived"]=value;if(value)meta.remove("dangerousAllowed");all[id]=meta;store.data["sessionMeta"]=all;
  if(!value)for(const auto &entry:sessionIndex)if(entry.toMap()["id"]==id&&!entry.toMap()["workspace"].toString().isEmpty()){
    const auto project=ensureProject(entry.toMap()["workspace"].toString(),true);auto projects=store.data["projects"].toList();for(auto &item:projects)if(item.toMap()["id"]==project["id"]){auto p=item.toMap();p["archived"]=false;item=p;}store.data["projects"]=projects;
  }
  store.save();if(value&&view->id==id)newSession();emit chatChanged();
}
void Backend::archiveProject(QString id,bool value){
  if(files->busy())return;QString path;auto projects=store.data["projects"].toList();
  for(auto &entry:projects){auto p=entry.toMap();if(p["id"]==id){path=p["path"].toString();p["archived"]=value;entry=p;}}
  if(path.isEmpty())return;store.data["projects"]=projects;auto all=store.data["sessionMeta"].toMap();
  for(const auto &entry:sessionIndex){const auto session=entry.toMap();if(session["workspace"].toString().isEmpty()||U::cleanPath(session["workspace"].toString())!=U::cleanPath(path))continue;
    const auto key=session["id"].toString();auto meta=all.value(key).toMap();meta["archived"]=value;if(value)meta.remove("dangerousAllowed");all[key]=meta;
  }
  store.data["sessionMeta"]=all;
  if(value&&U::cleanPath(view->workspace)==U::cleanPath(path)){store.data["activeProject"]="";store.data["workspace"]="";activate(fresh());}
  store.save();emit chatChanged();
}
void Backend::removeProject(QString id) { files->deleteProject(id); }
void Backend::openProject(QString id) {
  for (auto v : store.data["projects"].toList())
    if (v.toMap()["id"] == id) {
      setWorkspace(v.toMap()["path"].toString());
      return;
    }
}
void Backend::revealProject(QString id) {
  for (auto v : store.data["projects"].toList())
    if (v.toMap()["id"] == id)
      QDesktopServices::openUrl(
          QUrl::fromLocalFile(v.toMap()["path"].toString()));
}
void Backend::renameProject(QString id, QString title) {
  title = title.trimmed().left(100);
  if (title.isEmpty())
    return;
  auto rows = store.data["projects"].toList();
  for (auto &v : rows) {
    auto p = v.toMap();
    if (p["id"] == id) {
      p["name"] = title;
      v = p;
    }
  }
  store.data["projects"] = rows;
  store.save();
  emit changed();
  emit chatChanged();
}
void Backend::toggleProject(QString id) {
  if (collapsed.contains(id))
    collapsed.remove(id);
  else
    collapsed.insert(id);
  emit chatChanged();
}
void Backend::dropProjects(QString raw,QString project) {
  QVariantList imports;
  for(const auto &value:QJsonDocument::fromJson(raw.toUtf8()).array()) {
    const QUrl url(value.toString());
    if(url.isLocalFile() && QFileInfo(url.toLocalFile()).isDir())setWorkspace(value.toString());
    else imports<<value.toString();
  }
  if(!imports.isEmpty())files->importFiles(QString::fromUtf8(QJsonDocument::fromVariant(imports).toJson(QJsonDocument::Compact)),project);
}
void Backend::attachChatSelection(QString raw) {
  if (selectionPreparing) return;
  if (view->attachments.size() >= 20) { emit toast("最多添加 20 个附件"); return; }
  const auto range = QJsonDocument::fromJson(raw.toUtf8()).object().toVariantMap();
  if (!range.contains("anchor") || !range.contains("cursor")) return;
  const auto session = view;
  const auto epoch = selectionEpoch, revision = chat.contentRevision();
  const auto rows = chat.rows;
  const auto workspace = session->workspace.isEmpty() ? store.data["workspace"].toString() : session->workspace;
  const auto embedded = QString(":/qt/qml/Umeko/App/app/qml/markdown.js");
  const auto scriptPath = QFile::exists(embedded) ? embedded : root + "/app/qml/markdown.js";
  selectionPreparing = true;
  emit attachmentsChanged();
  auto watcher = new QFutureWatcher<QVariantMap>(this);
  connect(watcher, &QFutureWatcher<QVariantMap>::finished, this,
          [this, watcher, session, epoch, revision] {
    const auto result = watcher->result();
    watcher->deleteLater();
    selectionPreparing = false;
    auto item = result["item"].toMap();
    const bool valid = !closing && session == view && epoch == selectionEpoch && revision == chat.contentRevision();
    if (!item.isEmpty() && valid && session->attachments.size() < 20) {
      item["id"] = U::uuid();
      session->attachments << item;
    } else if (!item.isEmpty()) {
      const auto path = item["path"].toString();
      (void)QtConcurrent::run([path] { QFile::remove(path); });
      if (valid) emit toast("最多添加 20 个附件");
    } else if (valid && result.contains("error")) {
      emit toast("无法附加所选内容：" + result["error"].toString());
    }
    emit attachmentsChanged();
  });
  watcher->setFuture(QtConcurrent::run([scriptPath, rows, range, workspace] {
    try {
      QFile file(scriptPath);
      if (!file.open(QIODevice::ReadOnly)) throw std::runtime_error("无法读取文本排版脚本");
      const auto text = U::selectedChatText(QString::fromUtf8(file.readAll()), rows, range);
      return QVariantMap{{"item", U::writeSelectionAttachment(workspace, text)}};
    } catch (const std::exception &error) {
      return QVariantMap{{"error", QString::fromUtf8(error.what())}};
    }
  }));
}

bool Backend::addAttachments(QString raw) {
  bool accepted = false;
  for (auto v : QJsonDocument::fromJson(raw.toUtf8()).array()) {
    auto path = U::cleanPath(v.toString());
    QFileInfo file(path);
    if (!file.exists() || path.contains('\n'))
      continue;
    bool present = false;
    for (auto item : view->attachments)
      if (item.toMap()["path"] == path)
        present = true;
    if (present) {
      accepted = true;
      continue;
    }
    if (view->attachments.size() >= 20) {
      emit toast("最多添加 20 个附件");
      break;
    }
    QVariantMap item{{"id", U::uuid()},
                     {"name", file.fileName()},
                     {"path", path},
                     {"kind", file.isDir() ? "folder" : "file"}};
    QImageReader reader(path);
    if (file.isFile() && reader.canRead() && file.size() <= 10 * 1024 * 1024) {
      auto size = reader.size();
      if (size.width() > 0 && size.height() > 0 &&
          qint64(size.width()) * size.height() <= 40000000) {
        QFile input(path);
        if (input.open(QIODevice::ReadOnly)) {
          item["kind"] = "image";
          item["data"] = QString::fromLatin1(input.readAll().toBase64());
          auto format = reader.format();
          item["mime"] =
              QString("image/%1")
                  .arg(format == "jpg" ? "jpeg" : QString::fromLatin1(format));
        }
      }
    }
    view->attachments << item;
    accepted = true;
  }
  emit attachmentsChanged();
  return accepted;
}
bool Backend::pasteAttachments() {
  auto mime = QGuiApplication::clipboard()->mimeData();
  if (!mime)
    return false;
  QVariantList urls;
  QStringList uriText, pathText, nativePathText;
  for (const auto &url : mime->urls()) {
    if (!url.isLocalFile())
      continue;
    urls << url.toString();
    uriText << url.toString();
    pathText << url.toLocalFile();
    nativePathText << QDir::toNativeSeparators(url.toLocalFile());
  }
  // Code may carry URI/image metadata. Preserve file-manager/file-card copies
  // whose text is just the same file list; otherwise let TextArea paste text.
  const auto clipboardText = mime->text();
  auto text = clipboardText;
  text.replace("\r\n", "\n");
  while (text.endsWith('\n'))
    text.chop(1);
  if (!clipboardText.isEmpty() &&
      (urls.isEmpty() || (text != uriText.join('\n') &&
                          text != pathText.join('\n') &&
                          text != nativePathText.join('\n'))))
    return false;
  if (!urls.isEmpty() &&
      addAttachments(QString::fromUtf8(
          QJsonDocument::fromVariant(urls).toJson(QJsonDocument::Compact))))
    return true;
  if (mime->hasImage()) {
    auto image = QGuiApplication::clipboard()->image();
    if (image.isNull() || image.width() * qint64(image.height()) > 40000000)
      return false;
    auto path = store.directory + "/attachments/clipboard-" +
                U::uuid().left(12) + ".png";
    QDir().mkpath(QFileInfo(path).absolutePath());
    if (image.save(path)) {
      return addAttachments(QString::fromUtf8(
          QJsonDocument(QJsonArray{QUrl::fromLocalFile(path).toString()})
              .toJson(QJsonDocument::Compact)));
    }
  }
  return false;
}
void Backend::removeAttachment(QString id) {
  for (int i = view->attachments.size() - 1; i >= 0; --i)
    if (view->attachments[i].toMap()["id"] == id)
      view->attachments.removeAt(i);
  emit attachmentsChanged();
}
void Backend::selectModel(QString id, QString model) {
  if (busy()) {
    emit toast("请等待当前任务结束后切换模型");
    return;
  }
  const bool group = id == U::modelGroupProvider;
  const auto catalog = modelCatalog();
  const bool valid = group
      ? (model == U::modelGroupId && view->backend == "pi" && !modelGroupDescriptor().isEmpty())
      : std::any_of(catalog.cbegin(), catalog.cend(), [&](const QVariant &row) {
          const auto entry = row.toMap();
          return entry["provider"] == id && entry["id"] == model;
        });
  if (!valid) {
    emit toast("请选择已配置的模型");
    return;
  }
  if (view->process && group != modelGroupSelected()) {
    if (view->subagentsActive) {
      emit toast("请等待当前任务结束后切换模型");
      return;
    }
    view->stale = true;
  }
  view->provider = id;
  view->model = model;
  rememberModelSelection(view);
  reconcileReasoning(view);
  view->usage.clear();
  if (!view->id.isEmpty()) {
    indexSession(view);
    saveSessions();
  }
  store.save();
  emit changed();
  emit reasoningChanged();
  emit contextUsageChanged();
  if (view->backend == "dsh") switchDshConfig(view);
  else if (!group) ensureModelReasoningDetection(id, model);
}
static QVariantList modelMappings(QVariantList input, QVariantList previous, QSet<QString> &aliases) {
  QVariantList models;
  for (auto value : input) {
    if (value.metaType().id() != QMetaType::QVariantMap) throw std::runtime_error("模型映射必须是对象");
    auto m = value.toMap();
    const auto upstream = m["upstream"].toString().trimmed();
    auto alias = m["alias"].toString().trimmed();
    QVariantMap old;
    for (auto row : previous) if (row.toMap()["alias"] == alias && !alias.isEmpty()) { old = row.toMap(); break; }
    if (old.isEmpty()) for (auto row : previous) if (row.toMap()["upstream"] == upstream) { old = row.toMap(); break; }
    if (alias.isEmpty()) alias = old.value("alias", upstream).toString();
    if (upstream.isEmpty() || alias.isEmpty() || aliases.contains(alias) || alias.contains(QRegularExpression("\\s"))) throw std::runtime_error("模型 ID 不能为空；别名不能重复或包含空白");
    aliases.insert(alias); m["upstream"] = upstream; m["alias"] = alias;
    models << U::normalizeModel(m, old);
  }
  return models;
}
bool Backend::saveProvider(QString id, QString name, QString api, QString url,
                           QString key, QString raw) {
  if (!id.isEmpty() && modelsBusy(id)) {
    emit toast("该供应商仍有任务运行");
    return false;
  }
  try {
    QUrl base(url.trimmed());
    if (!base.isValid() ||
        !QStringList{"http", "https"}.contains(base.scheme()) ||
        base.host().isEmpty() || !base.userInfo().isEmpty() ||
        base.hasQuery() || base.hasFragment())
      throw std::runtime_error("请输入有效的 HTTP / HTTPS API 地址");
    if (!QStringList{"openai", "anthropic"}.contains(api) ||
        name.trimmed().isEmpty())
      throw std::runtime_error("请填写供应商名称和协议");
    QJsonParseError error;
    auto doc = QJsonDocument::fromJson(raw.toUtf8(), &error);
    if (!doc.isArray() || doc.array().isEmpty())
      throw std::runtime_error("请添加至少一个模型");
    QSet<QString> aliases;
    for (auto pv : store.data["providers"].toList())
      if (pv.toMap()["id"] != id)
        for (auto m : pv.toMap()["models"].toList())
          aliases.insert(m.toMap()["alias"].toString());
    auto old = provider(id);
    const auto models = modelMappings(doc.array().toVariantList(), old["models"].toList(), aliases);
    if (id.isEmpty())
      id = U::uuid();
    bool hasKey = old.value("hasKey", false).toBool();
    if (!key.isEmpty()) {
      if (!store.setSecret("provider:" + id, key.toUtf8()))
        throw std::runtime_error("无法保存供应商凭据，请检查系统密钥环");
      hasKey = true;
    }
    QVariantMap record{
        {"id", id},
        {"name", name.trimmed().left(100)},
        {"api", api},
        {"baseUrl", base.toString().remove(QRegularExpression("/+$"))},
        {"hasKey", hasKey},
        {"proxy", old.value("proxy", QVariantMap{})},
        {"models", models}};
    for (const auto &field : {"presetId", "presetRegion", "accountAlias", "wireApi"})
      if (old.contains(field)) record[field] = old[field];
    auto rows = store.data["providers"].toList();
    bool replaced = false;
    for (auto &v : rows)
      if (v.toMap()["id"] == id) {
        v = record;
        replaced = true;
      }
    if (!replaced)
      rows << record;
    store.data["providers"] = rows;
    invalidate();
    notify();
    for(const auto &value:store.data["providers"].toList())queueReasoningDetection(value.toMap()["id"].toString());
    return true;
  } catch (const std::exception &e) {
    emit toast(QString::fromUtf8(e.what()));
    return false;
  }
}
void Backend::removeProvider(QString id) {
  if (provider(id)["api"] == "plugin") {
    providers->remove(id);
    return;
  }
  if (modelsBusy(id)) {
    emit toast("该供应商仍有任务运行");
    return;
  }
  auto rows = store.data["providers"].toList();
  for (int i = rows.size() - 1; i >= 0; --i)
    if (rows[i].toMap()["id"] == id)
      rows.removeAt(i);
  store.data["providers"] = rows;
  store.setSecret("provider:" + id, {});
  invalidate();
  notify();
}
bool Backend::saveMappings(QString raw) {
  if (modelsBusy()) {
    emit toast("请等待任务结束后修改模型映射");
    return false;
  }
  try {
    QSet<QString> aliases;
    const auto document = QJsonDocument::fromJson(raw.toUtf8());
    if (!document.isArray()) throw std::runtime_error("模型映射必须是数组");
    auto input = document.array().toVariantList();
    auto rows = store.data["providers"].toList();
    for (auto &v : rows) {
      auto p = v.toMap();
      QSet<QString> oldIds;
      for (auto old : p["models"].toList()) oldIds.insert(old.toMap()["upstream"].toString());
      QVariantList selected;
      for (auto row : input) if (row.toMap()["provider"] == p["id"]) selected << row;
      const auto models = modelMappings(selected, p["models"].toList(), aliases);
      QSet<QString> ids;
      for (auto m : models)
        ids.insert(m.toMap()["upstream"].toString());
      if ((models.isEmpty() && !oldIds.isEmpty()) ||
          (p["api"] == "plugin" && ids != oldIds))
        throw std::runtime_error(
            "保留至少一个模型；插件模型 ID 请通过刷新获取");
      p["models"] = models;
      v = p;
    }
    store.data["providers"] = rows;
    invalidate();
    notify();
    emit toast("模型映射已保存");
    return true;
  } catch (const std::exception &e) {
    emit toast(QString::fromUtf8(e.what()));
    return false;
  }
}
QVariantList Backend::proxyKeys() const {
  QVariantList out;
  for (auto v : store.data["server"].toMap()["keys"].toList()) {
    auto k = v.toMap();
    k["maskedKey"] = k["hint"];
    k.remove("digest");
    k.remove("hint");
    out << k;
  }
  return out;
}
QStringList Backend::proxyAddresses() const {
  QStringList out{"127.0.0.1"};
  if (!store.data["server"].toMap()["lan"].toBool())
    return out;
  QMap<QString, int> candidates;
  for (auto iface : QNetworkInterface::allInterfaces()) {
    if (!(iface.flags() & QNetworkInterface::IsUp) || (iface.flags() & QNetworkInterface::IsLoopBack))
      continue;
    for (auto entry : iface.addressEntries()) {
      auto ip = entry.ip();
      if (ip.protocol() != QAbstractSocket::IPv4Protocol || ip.isLoopback() || ip.isNull() || ip.isMulticast()) continue;
      auto text = ip.toString();
      if (text.startsWith("169.254.") || text == "0.0.0.0" || text == "255.255.255.255") continue;
      const bool virtualInterface = QRegularExpression("^(docker|veth|virbr|br-|tun|tap|utun|tailscale|wg)", QRegularExpression::CaseInsensitiveOption).match(iface.name()).hasMatch();
      const bool physical = iface.type() == QNetworkInterface::Ethernet || iface.type() == QNetworkInterface::Wifi;
      const int rank = (virtualInterface ? 100 : 0) + (physical ? 0 : 10) + ((iface.flags() & QNetworkInterface::IsPointToPoint) ? 1 : 0);
      if (!candidates.contains(text) || rank < candidates[text]) candidates[text] = rank;
    }
  }
  auto addresses = candidates.keys();
  std::stable_sort(addresses.begin(), addresses.end(), [&](const auto &a, const auto &b) {return candidates[a] < candidates[b];});
  return out + addresses;
}
QString Backend::generateProxyKey() {
  return "umeko-" +
         QString::fromLatin1(U::random(32).toBase64(
             QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
}
QVariantMap Backend::takeCreatedProxyKey() {
  auto value = createdKey;
  createdKey.clear();
  return value;
}
bool Backend::saveProxyKey(QString id, QString name, QString value) {
  name = name.trimmed();
  value = value.trimmed();
  auto server = store.data["server"].toMap();
  auto rows = server["keys"].toList();
  if (name.isEmpty() || name.size() > 80 ||
      name.contains(QRegularExpression("[\\x00-\\x1f]"))) {
    emit toast("Key 名称需为 1–80 个字符");
    return false;
  }
  if (id.isEmpty() && rows.size() >= 100) {
    emit toast("最多创建 100 个 Key");
    return false;
  }
  QVariantMap previous;
  for (auto row : rows)
    if (row.toMap()["id"] == id)
      previous = row.toMap();
  if (id.isEmpty() && value.isEmpty())
    value = generateProxyKey();
  if (!value.isEmpty() && !QRegularExpression("^[A-Za-z0-9._~-]{16,256}$")
                               .match(value)
                               .hasMatch()) {
    emit toast("Key 需为 16–256 位字母、数字或 . _ ~ -");
    return false;
  }
  auto digest = value.isEmpty() ? previous["digest"].toString()
                                : U::sha(value.toLatin1());
  for (auto row : rows) {
    auto k = row.toMap();
    if (k["id"] != id && (k["name"] == name || k["digest"] == digest)) {
      emit toast("Key 名称或值已存在");
      return false;
    }
  }
  bool fresh = id.isEmpty();
  if (fresh)
    id = U::uuid();
  auto record = previous;
  record["id"] = id;
  record["name"] = name;
  record["digest"] = digest;
  record["hint"] = value.isEmpty() ? previous["hint"]
                                   : QVariant("••••••••" + value.right(4));
  record["enabled"] = previous.value("enabled", true);
  record["createdAt"] = previous.value("createdAt", U::stamp());
  record["lastUsedAt"] = previous.value("lastUsedAt", "");
  if (fresh)
    rows << record;
  else
    for (auto &row : rows)
      if (row.toMap()["id"] == id)
        row = record;
  server["keys"] = rows;
  store.data["server"] = server;
  createdKey = value.isEmpty()
                   ? QVariantMap{}
                   : QVariantMap{{"id", id}, {"name", name}, {"key", value}};
  notify();
  return true;
}
void Backend::setProxyKeyEnabled(QString id, bool enabled) {
  auto server = store.data["server"].toMap();
  auto rows = server["keys"].toList();
  for (auto &v : rows) {
    auto k = v.toMap();
    if (k["id"] == id) {
      k["enabled"] = enabled;
      v = k;
    }
  }
  server["keys"] = rows;
  store.data["server"] = server;
  notify();
}
void Backend::revokeProxyKey(QString id) {
  auto server = store.data["server"].toMap();
  auto rows = server["keys"].toList();
  for (int i = rows.size() - 1; i >= 0; --i)
    if (rows[i].toMap()["id"] == id)
      rows.removeAt(i);
  server["keys"] = rows;
  store.data["server"] = server;
  notify();
}
bool Backend::saveServer(int port, bool openai, bool anthropic, bool lan) {
  if (port < 1024 || port > 65535 || (!openai && !anthropic)) {
    emit toast("端口范围为 1024–65535，至少启用一种协议");
    return false;
  }
  auto server = store.data["server"].toMap();
  auto before = server;
  server["port"] = port;
  server["openai"] = openai;
  server["anthropic"] = anthropic;
  server["lan"] = lan;
  store.data["server"] = server;
  if (!store.save()) {
    store.data["server"] = before;
    return false;
  }
  gatewayWrite(
      {{"type", "server"}, {"enabled", publicRunning}, {"settings", server}});
  emit changed();
  return true;
}
void Backend::toggleServer() {
  if (!gatewayPort) {
    emit toast("请先安装 Node.js 22.19+ 并重新加载");
    return;
  }
  bool enabled = false;
  for (auto k : store.data["server"].toMap()["keys"].toList())
    enabled |= k.toMap()["enabled"].toBool();
  if (!publicRunning && !enabled) {
    emit toast("请先创建并启用至少一个 API Key");
    return;
  }
  gatewayWrite({{"type", "server"},
                {"enabled", !publicRunning},
                {"settings", store.data["server"]}});
}
void Backend::gatewayStart() {
  if (gateway || closing)
    return;
  auto program = U::node();
  if (program.isEmpty()) {
    kernelMessage = "需要 Node.js 22.19+";
    emit changed();
    return;
  }
  gateway = new QProcess(this);
  U::hideConsole(gateway);
  gateway->setProcessEnvironment(U::environment());
  auto networkEnv = U::environment();
  const auto systemEnv = QProcessEnvironment::systemEnvironment();
  for (const auto &key : systemEnv.keys())
    if (key.toUpper().endsWith("_PROXY"))
      networkEnv.insert(key, systemEnv.value(key));
  gateway->setProcessEnvironment(networkEnv);
  gateway->setProgram(program);
  gateway->setArguments({root + "/runtime/gateway.mjs"});
  connect(gateway, &QProcess::started, this, [this] { configureGateway(); });
  connect(gateway, &QProcess::readyReadStandardOutput, this, [this] {
    gatewayBuffer += gateway->readAllStandardOutput();
    while (gatewayBuffer.contains('\n')) {
      auto i = gatewayBuffer.indexOf('\n');
      auto line = gatewayBuffer.left(i);
      gatewayBuffer.remove(0, i + 1);
      gatewayEvent(QJsonDocument::fromJson(line).object().toVariantMap());
    }
  });
  connect(gateway, &QProcess::readyReadStandardError, this,
          [this] { gateway->readAllStandardError(); });
  connect(gateway, &QProcess::finished, this, [this] {
    if (closing)
      return;
    gatewayPort = 0;
    publicRunning = false;
    kernelMessage = "模型网关已退出，请重新加载 Agent";
    auto old = gateway;
    gateway = nullptr;
    old->deleteLater();
    emit changed();
    emit toast(kernelMessage);
  });
  gateway->start();
}
void Backend::gatewayWrite(QVariantMap payload) {
  if (gateway && gateway->state() == QProcess::Running)
    gateway->write(
        QJsonDocument::fromVariant(payload).toJson(QJsonDocument::Compact) +
        '\n');
}
void Backend::configureGateway() {
  QVariantList rows;
  for (auto v : store.data["providers"].toList()) {
    auto p = v.toMap();
    if (p["hasKey"].toBool())
      p["key"] =
          QString::fromUtf8(store.secret("provider:" + p["id"].toString()));
    if (p["proxy"].toMap().value("mode", "system") == "system") {
      const auto choices = QNetworkProxyFactory::systemProxyForQuery(
          QNetworkProxyQuery(QUrl(p["baseUrl"].toString())));
      for (const auto &proxy : choices)
        if (proxy.type() == QNetworkProxy::HttpProxy &&
            !proxy.hostName().isEmpty()) {
          QUrl address;
          address.setScheme("http");
          address.setHost(proxy.hostName());
          address.setPort(proxy.port());
          p["systemProxy"] = address.toString();
          break;
        }
    }
    rows << p;
  }
  gatewayWrite({{"type", "configure"},
                {"token", privateToken},
                {"diagnosticsDir", store.directory + "/request-errors"},
                {"providers", rows},
                {"python", providers->resolvePython()},
                {"multimodal", store.data["multimodal"]},
                {"requestHeaders", store.data.value("requestHeaders",QVariantList{})},
                {"generationDirectory",store.directory+"/generation-transfer"},
                {"models", modelCatalog()},
                {"modelGroup", gatewayModelGroup()},
                {"settings", store.data["server"]}});
}
void Backend::gatewayEvent(QVariantMap payload) {
  auto type = payload["type"].toString();
  if (type == "ready") {
    gatewayPort = payload["port"].toInt();
    kernelMessage = "就绪";
    emit changed();
  } else if (type == "provider") {
    providers->complete(payload["id"].toString(),
                        payload["provider"].toString(),
                        payload["body"].toMap());
  } else if (type == "provider-cancel") {
    providers->cancel(payload["id"].toString());
  } else if (type == "server") {
    publicRunning = payload["running"].toBool();
    if (!payload.value("ok", true).toBool()) {
      auto actual = payload["settings"].toMap();
      auto server = store.data["server"].toMap();
      for (auto key : {"port", "lan", "openai", "anthropic"})
        if (actual.contains(key))
          server[key] = actual[key];
      store.data["server"] = server;
      store.save();
      emit toast(payload.value("error", "代理服务启动失败").toString());
    }
    emit changed();
  } else if (type == "key-used") {
    auto server = store.data["server"].toMap();
    auto keys = server["keys"].toList();
    for (auto &v : keys) {
      auto k = v.toMap();
      if (k["id"] == payload["id"]) {
        k["lastUsedAt"] = payload["at"];
        v = k;
      }
    }
    server["keys"] = keys;
    store.data["server"] = server;
    emit proxyKeysChanged();
  }
}
void Backend::close() {
  if (conversationSearch) conversationSearch->close();
  if(management) management->cancelInstall();
  desktopExtensions->close();
  if (documents) documents->cancel();
  if (closing)
    return;
  closing = true;
  sidebarRefresh.stop();
  if(dshRuntime)dshRuntime->close();
  dshSaveTimer.stop();dshWriter.waitForFinished();flushDsh();dshWriter.waitForFinished();dshSaveTimer.stop();
  for(auto s:records)if(s->dshPreparing){s->dshPreparing->kill();s->dshPreparing->waitForFinished(2000);}
  const auto probes=reasoningJobs.values();
  cancelReasoningDetection();
  reasoningQueue.stop();
  for(const auto &process:probes)if(process && process->state()!=QProcess::NotRunning)process->waitForFinished(1000);
  reasoningJobs.clear();
  if (about) about->closeDownload();
  if (skills) skills->close();
  if(view && !view->id.isEmpty())setMetadata(view->id,{{"viewport",QVariantMap{{"index",view->scrollIndex},{"offset",view->scrollY},{"follow",view->followTail}}}});
  appearanceSave.stop();
  previewLoader->cancel();
  children->close();
  streaming.stop();
  providers->close();
  for (auto record : records)
    if (record->process) {
      writePi(record, {{"type", "shutdown"}});
      record->process->closeWriteChannel();
    }
  for (auto record : records)
    if (record->process && !record->process->waitForFinished(record->backend=="dsh"?11000:2500)) {
      record->process->terminate();
      if (!record->process->waitForFinished(1000)) {
        record->process->kill();
        record->process->waitForFinished(1000);
      }
    }
  if (gateway) {
    gatewayWrite({{"type", "shutdown"}});
    gateway->closeWriteChannel();
    if (!gateway->waitForFinished(2500)) {
      gateway->kill();
      gateway->waitForFinished(1000);
    }
  }
  store.save();
  saveSessions();
}
void Backend::injectDemo() {
  const auto widget=qEnvironmentVariable("UMEKO_DEMO_WIDGET");
  if(!widget.isEmpty()){desktopExtensions->openPage(widget);return;}
  const auto preview = normalizeWebUrl(qEnvironmentVariable("UMEKO_WEB_PREVIEW_URL"));
  const auto document = qEnvironmentVariable("UMEKO_DOCUMENT_PREVIEW_PATH");
  const auto input = QJsonDocument::fromJson(document.toUtf8());
  const auto paths = input.isArray() ? input.array().toVariantList() : QVariantList{document};
  QVariantList documents;
  for (const auto &value : paths.mid(0, 11)) {
    const auto path = value.toString(), kind = U::documentKind(path);
    if (QFileInfo(path).isAbsolute() && !kind.isEmpty()) documents << QVariantMap{{"path", path}, {"kind", kind}, {"title", QFileInfo(path).fileName()}};
  }
  if ((qEnvironmentVariableIsSet("UMEKO_WEB_PREVIEW_URL") && !preview.isEmpty()) || !documents.isEmpty()) {
    store.data["theme"] = "light";
    store.data["dark"] = false;
    view->id = "webview-preview";
    view->title = documents.isEmpty() ? "侧边网页预览" : "产物预览";
    view->messages = {QVariantMap{{"role", "user"}, {"text", documents.isEmpty() ? "打开这个网页。" : "看看这些产物。"}},
                      QVariantMap{{"role", "assistant"}, {"text", "已展示。"}}};
    QVariantList media;
    if (!preview.isEmpty() && qEnvironmentVariableIsSet("UMEKO_WEB_PREVIEW_URL"))
      media << QVariantMap{{"path", preview}, {"url", preview}, {"kind", "web"}, {"title", "Umeko 网页预览"}, {"presentation", "webview"}};
    media << documents;
    QVariantList arguments;
    for (const auto &value : media) arguments << QVariantMap{{"path", value.toMap()["path"]}};
    event(view, {{"type", "tool"}, {"id", "web-preview"}, {"name", "submit_to_chatbox"}, {"state", "done"},
                {"args", QVariantMap{{"items", arguments}}},
                {"media", media}});
    emit appearanceChanged(); emit changed(); emit chatChanged();
    return;
  }
  auto path = store.directory + "/umeko-notes";
  QDir().mkpath(path);
  auto p = ensureProject(path, true);
  store.data["workspace"] = path;
  store.data["activeProject"] = p["id"];
  if (!store.data["theme"].toString().startsWith("custom:")) store.data["theme"] = "yanami";
  store.data["dark"] = false;
  store.data["providers"] = QVariantList{QVariantMap{
      {"id", "demo"},
      {"api", "openai"},
      {"name", "My Provider"},
      {"baseUrl", "https://api.example.com/v1"},
      {"models", QVariantList{QVariantMap{{"upstream", "workspace-model"},
                                          {"alias", "workspace-model"},
                                          {"contextWindow", 262144},
                                          {"contextWindowAuto", false},
                                          {"vision", true},
                                          {"visionAuto", false}}}}}};
  store.data["selectedProvider"] = "demo";
  store.data["selectedModel"] = "workspace-model";
  view->id = "documentation-demo";
  view->workspace = path;
  view->title = "搭建一个轻量文档站";
  view->provider = "demo";
  view->model = "workspace-model";
  view->usage = {{"tokens", 18432},
                 {"contextWindow", 262144},
                 {"percent", 7.03125},
                 {"model", "workspace-model"}};
  view->messages = {
      QVariantMap{
          {"role", "user"},
          {"text",
           "帮我把笔记项目整理成一个轻量文档站，保留 Markdown，并加上搜索。"},
          {"error", false}},
      QVariantMap{
          {"role", "assistant"},
          {"thinking", "先检查现有目录，把内容与站点配置分开。保留 Markdown "
                       "源文件，使用静态索引，便于离线预览和后续维护。"},
          {"text", "我先检查笔记目录，再整理导航和搜索配置。"},
          {"tools",
           QVariantList{
               QVariantMap{
                   {"id", "read-notes"},
                   {"name", "ls"},
                   {"arguments", QVariantMap{{"path", "notes"}}},
                   {"state", "done"},
                   {"result", "getting-started.md\narchitecture.md\nideas.md"}},
               QVariantMap{
                   {"id", "write-site"},
                   {"name", "write"},
                   {"arguments", QVariantMap{{"path", "site.config.ts"}}},
                   {"path", "/workspace/umeko-notes/site.config.ts"},
                   {"state", "done"},
                   {"result", "Site configuration saved."}},
               QVariantMap{
                   {"id", "check-site"},
                   {"name", "bash"},
                   {"arguments", QVariantMap{{"command", "npm run build"}}},
                   {"state", "done"},
                   {"result",
                    "Static pages and local search index generated."}}}}},
      QVariantMap{
          {"role", "assistant"},
          {"error", false},
          {"text",
           "文档站的结构已经整理好了。\n\n- **内容保留**：继续在 `notes/` "
           "中编辑 Markdown。\n- "
           "**本地搜索**：构建时生成索引，预览时无需外部服务。\n- "
           "**清晰导航**：入门、架构与想法分开管理。\n\n```typescript\nexport "
           "default {\n  title: 'Umeko Notes',\n  contentDir: './notes',\n  "
           "search: { provider: 'local' },\n}\n```\n\n运行 `npm run dev` "
           "即可预览，下一步可以继续调整首页。"}}};
  if (language() == "en") {
    view->title = "Build a lightweight documentation site";
    auto user = view->messages[0].toMap(); user["text"] = "Turn my notes into a lightweight documentation site. Keep the Markdown files and add search."; view->messages[0] = user;
    auto work = view->messages[1].toMap(); work["thinking"] = "Inspect the notes, separate content from configuration, and generate a local search index for offline previews."; work["text"] = "I will inspect the notes, then set up navigation and search."; view->messages[1] = work;
    auto reply = view->messages[2].toMap(); reply["text"] = "The documentation site is ready.\n\n- **Your content stays yours:** edit Markdown in `notes/`.\n- **Local search:** the index is generated at build time.\n- **Clear navigation:** guides, architecture and ideas.\n\n```typescript\nexport default {\n  title: 'Umeko Notes',\n  contentDir: './notes',\n  search: { provider: 'local' },\n}\n```\n\nRun `npm run dev` to preview it."; view->messages[2] = reply;
  }
  view->scrollIndex = 0;
  view->scrollY = 0;
  view->followTail = false;
  indexSession(view);
  configureGateway();
  emit changed();
  emit chatChanged();
  emit contextUsageChanged();
  emit viewChanged();
}

QString Backend::normalizeWebUrl(QString raw) const {
  raw = raw.trimmed();
  if (!raw.contains("://")) raw.prepend("https://");
  const QUrl url(raw, QUrl::StrictMode);
  if (!url.isValid() || !QStringList{"http", "https"}.contains(url.scheme()) || url.host().isEmpty() || !url.userInfo().isEmpty()) return {};
  return url.toString(QUrl::FullyEncoded);
}
