#pragma once
#include "conversation_search.hpp"
#include "chatmodel.hpp"
#include "sidebar_model.hpp"
#include "store.hpp"
#include "webview_support.hpp"
#include "document_preview.hpp"
#include "subagents.hpp"
#include "desktop_plugins.hpp"
#include "skills.hpp"
#include "login_startup.hpp"
#include "dsh.hpp"
#include <QFuture>
#include "slash_commands.hpp"
#include "session_files.hpp"
#include <QtQuick>
#include <chrono>
#include <optional>

class Backend;
struct Session;
class Providers : public QObject {
  Q_OBJECT
  Q_PROPERTY(QVariantList rows READ rows NOTIFY changed)
  Q_PROPERTY(QVariantList packages READ packages NOTIFY changed)
  Q_PROPERTY(QVariantMap importError READ importError NOTIFY changed)
  Q_PROPERTY(QString pythonExecutable READ pythonExecutable NOTIFY changed)
public:
  explicit Providers(Backend *backend);
  QVariantList rows() const;
  QVariantList packages() const;
  QVariantMap importError() const { return m_importError; }
  QString pythonExecutable() const;
  QString resolvePython() const;
  Q_INVOKABLE bool importZip(QString url);
  Q_INVOKABLE bool addAccount(QString plugin, QString version);
  Q_INVOKABLE bool uninstall(QString plugin, QString version);
  Q_INVOKABLE bool login(QString id, QString raw);
  Q_INVOKABLE void cancelLogin(QString id);
  Q_INVOKABLE bool refreshModels(QString id);
  Q_INVOKABLE QString configJson(QString id) const;
  Q_INVOKABLE bool saveConfig(QString id, QString raw);
  Q_INVOKABLE bool saveModels(QString id, QString raw);
  Q_INVOKABLE void remove(QString id);
  Q_INVOKABLE bool exportResource(QString kind, QString url);
  Q_INVOKABLE QString resourceFile(QString kind) const;
  void complete(QString request, QString provider, QVariantMap body);
  void cancel(QString request);
  void close();
signals:
  void changed();

private:
  Backend *b;
  QSet<QString> busy;
  QSet<QString> logins;
  QVariantMap m_importError;
  QHash<QString, QString> statuses;
  QHash<QString, QProcess *> workers;
  QVariantMap manifest(QVariantMap provider) const;
  QString packageDir(QVariantMap provider) const;
  void invoke(QString id, QString method, QVariantMap params,
              std::function<void(QVariantMap)> done,
              std::function<void(QVariantMap)> event = {},
              QString requestKey = {});
  bool applyModels(QString id, QVariantList models, QString label = {});
};

class PiManagement : public QObject {
  Q_OBJECT
  Q_PROPERTY(bool busy READ busy NOTIFY changed)
  Q_PROPERTY(QVariantList extensions READ extensions NOTIFY changed)
  Q_PROPERTY(bool extensionsCurrent READ extensionsCurrent NOTIFY changed)
  Q_PROPERTY(QString status READ status NOTIFY changed)
  Q_PROPERTY(QString backupPath READ backupPath NOTIFY changed)
  Q_PROPERTY(bool installCancellable READ installCancellable NOTIFY changed)
  Q_PROPERTY(QString installState READ installState NOTIFY changed)
  Q_PROPERTY(QString installMessage READ installMessage NOTIFY changed)
  Q_PROPERTY(QVariantMap npmConfig READ npmConfig NOTIFY changed)
  Q_PROPERTY(QString npmStatus READ npmStatus NOTIFY changed)
  Q_PROPERTY(QVariantMap extensionUpdate READ extensionUpdate NOTIFY changed)
  Q_PROPERTY(QVariantMap extensionDetails READ extensionDetails NOTIFY changed)
  Q_PROPERTY(QVariantMap extensionModes READ extensionModes NOTIFY changed)
public:
  explicit PiManagement(Backend *backend);
  bool busy() const { return m_busy; }
  QVariantList extensions() const { return m_extensions; }
  bool extensionsCurrent() const;
  QString status() const { return m_status; }
  QString backupPath() const { return m_backup; }
  bool installCancellable() const { return m_installActive && !m_installCancelled; }
  Q_INVOKABLE void cancelInstall();
  QString installState() const { return m_installState; }
  QString installMessage() const { return m_installMessage; }
  QVariantMap npmConfig() const;
  QString npmStatus() const { return m_npmStatus; }
  QVariantMap extensionUpdate() const { return m_extensionUpdate; }
  QVariantMap extensionDetails() const { return m_extensionDetails; }
  QVariantMap extensionModes() const;
  Q_INVOKABLE void loadExtensionDetails(QString id);
  Q_INVOKABLE void setExtensionMode(QString id, QString mode);
  void setToolVisible(QString name, bool visible);
  QVariantMap capabilityProfile() const;
  QVariantList capabilityExtensions() const;
  QVariantMap capabilityTools(QString id, QString query = {}, int offset = 0, int limit = 100) const;
  QVariantMap configureCapabilities(QString action, QVariantMap args);
  Q_INVOKABLE void checkExtensionUpdate(QString id);
  Q_INVOKABLE bool saveNpmConfig(QString raw);
  Q_INVOKABLE void testNpmConfig();
  Q_INVOKABLE void scan();
  Q_INVOKABLE void refresh();
  Q_INVOKABLE void setExtensionEnabled(QString id, bool enabled);
  Q_INVOKABLE void openCatalog();
  Q_INVOKABLE void resetInstall();
  Q_INVOKABLE void installExtension(QString command, bool local);
  Q_INVOKABLE void installPackage(QString source, bool local);
  Q_INVOKABLE void uninstallPackage(QString id);
  Q_INVOKABLE void addMcp(QString text, bool local);
  Q_INVOKABLE void openTerminal();
  Q_INVOKABLE void setRecoveryMode(bool enabled);
  Q_INVOKABLE void restoreFactory();
  Q_INVOKABLE void openBackup();

private:
  QString m_npmStatus;
  Backend *b;
  bool m_busy = false;
  QVariantList m_extensions;
  QVariantMap m_extensionUpdate, m_extensionDetails;
  void saveModes(std::shared_ptr<Session> session);
  QByteArray m_resourceContext;
  QString m_status, m_backup, m_installState = "idle", m_installMessage;
  void resource(QVariantMap action, bool invalidate = false);
  void packageOperation(QString source, bool local, QString operation);
  void resilientInstall(QString source, bool local);
  QPointer<QProcess> m_installProcess;
  bool m_installActive = false, m_installCancelled = false;
signals:
  void changed();
};

class AppAbout : public QObject {
  Q_OBJECT
  friend class NativeUiTests;
  Q_PROPERTY(QVariantMap info READ info CONSTANT)
  Q_PROPERTY(bool busy READ busy NOTIFY changed)
  Q_PROPERTY(QVariantMap release READ release NOTIFY changed)
  Q_PROPERTY(QString checkedAt READ checkedAt NOTIFY changed)
  Q_PROPERTY(QVariantMap download READ download NOTIFY changed)
  Q_PROPERTY(QVariantMap installation READ installation NOTIFY changed)
public:
  explicit AppAbout(Backend *backend,
                    QNetworkAccessManager *transport = nullptr);
  ~AppAbout() override;
  void closeDownload();
  QVariantMap info() const { return m_info; }
  bool busy() const { return m_busy; }
  QVariantMap release() const { return m_release; }
  QString checkedAt() const { return m_checked; }
  QVariantMap download() const { return m_download; }
  QVariantMap installation() const { return m_installation; }
  Q_INVOKABLE void checkUpdates();
  Q_INVOKABLE void startAutomaticChecks();
  Q_INVOKABLE void downloadUpdate();
  Q_INVOKABLE void installUpdate();
  Q_INVOKABLE void cancelUpdate();
  Q_INVOKABLE void showDownloadedUpdate();
  Q_INVOKABLE void openProject();
  Q_INVOKABLE void openAuthor();
  Q_INVOKABLE void openReleases();
  Q_INVOKABLE void copyInfo();
signals:
  void changed();

private:
  Backend *b;
  QVariantMap m_info, m_release, m_download;
  bool m_busy = false;
  bool m_minimal = false;
  QString m_checked;
  QNetworkAccessManager *network;
  QTimer m_automatic;
  QPointer<QProcess> m_downloadProcess;
  QByteArray m_downloadBuffer;
  QVariantMap m_downloadAsset;
  QString m_downloadVersion;
  QString m_updateProxy;
  bool downloadActive() const;
  void consumeDownload(QProcess *process);
  QString m_downloadDirectory;
  void readRelease(QUrl url, bool minimalChannel = false);
  void releaseResult(const QByteArray &raw, int code, bool minimalChannel);
  QVariantMap m_installation, updateJob;
  QString updateJobFile;
  void runUpdate();
  void launchInstaller(QString executable);
};

struct Session {
  QString backend = "pi";
  QString acpSessionId,dshHome;
  QVariantList dshOptions;
  QPointer<QProcess> dshPreparing;
  bool dshOwn=false,dshOwnFixed=false,dshInterrupted=false,dshPromptInterrupted=false;
  bool dangerousAllowed = false;
  QVariantMap pluginOwner, pluginPolicy;
  bool compactionRunning=false;
  QString compactionEvent;
  QString searchLeaf;
  QString globalAgent;
  std::optional<std::chrono::steady_clock::time_point> promptStarted;
  QString key = U::uuid(), id, file, workspace, model, provider,
          title = "新会话", draft, phase = "idle", action, status, greeting, petActivity;
  QVariantList messages, attachments, queue, tree, displaySnapshot;
  QVariantList subagents;
  bool subagentsActive = false;
  QVariantMap extensionModes, skillModes, piCapabilities;
  QStringList blockedTools;
  QString reasoningEffort = "off";
  QVariantMap resources{
      {"tools", QVariantList{}},       {"allTools", QVariantList{}},
      {"skills", QVariantList{}},      {"extensions", QVariantList{}},
      {"diagnostics", QVariantList{}}, {"commands", QVariantList{}},
      {"prompts", QVariantList{}},     {"mcp", QVariantList{}}},
      usage, approval, networkRetry;
  QPointer<QProcess> process;
  QByteArray buffer;
  bool ready = false, stale = false, optimistic = false, failed = false,
       cancelled = false, operation = false, followTail = true;
  int portrait = 0, scrollIndex = -1;
  double scrollY = -1;
  bool busy() const { return phase != "idle" || operation; }
};

class SessionPreview : public QObject {
  Q_OBJECT
public:
  explicit SessionPreview(Backend *backend);
  Q_INVOKABLE void prepare(QString id, int token);
  Q_INVOKABLE bool activate(int token, bool readOnly = false);
  Q_INVOKABLE void cancel();
signals:
  void ready(int token, bool ok);

private:
  Backend *b;
  int request = 0;
  bool reading = false;
  QVariantMap pending, prepared;
  void start();
};

class Backend : public QObject {
  Q_OBJECT
  friend class NativeUiTests;
  Q_PROPERTY(QVariantMap config READ config NOTIFY changed)
  Q_PROPERTY(QVariantList requestHeaders READ requestHeaders NOTIFY changed)
  Q_PROPERTY(QVariantList auxiliaryVisionModels READ auxiliaryVisionModels NOTIFY changed)
  Q_PROPERTY(QVariantList customThemes READ customThemes NOTIFY changed)
  Q_PROPERTY(QVariantMap themeStyle READ themeStyle NOTIFY changed)
  Q_PROPERTY(QVariantMap characterStyle READ characterStyle NOTIFY changed)
  Q_PROPERTY(QVariantList characterPacks READ characterPacks NOTIFY changed)
  Q_PROPERTY(QVariantList subagentCharacterPacks READ subagentCharacterPacks NOTIFY changed)
  Q_PROPERTY(QStringList characterNames READ characterNames NOTIFY changed)
  Q_PROPERTY(QVariantList messages READ messages NOTIFY chatChanged)
  Q_PROPERTY(
      QVariantList displayMessages READ displayMessages NOTIFY chatChanged)
  Q_PROPERTY(QObject *messageModel READ messageModel CONSTANT)
  Q_PROPERTY(QObject *providerPlugins READ providerPlugins CONSTANT)
  Q_PROPERTY(QObject *piManagement READ piManagement CONSTANT)
  Q_PROPERTY(QObject *slashCommands READ slashCommands CONSTANT)
  Q_PROPERTY(int messageCount READ messageCount NOTIFY chatChanged)
  Q_PROPERTY(QObject *sessionPreview READ sessionPreview CONSTANT)
  Q_PROPERTY(QObject *chatSearch READ chatSearch CONSTANT)
  Q_PROPERTY(QObject *appAbout READ appAbout CONSTANT)
  Q_PROPERTY(QObject *loginStartup READ loginStartup CONSTANT)
  Q_PROPERTY(QVariantList commonProviders READ commonProviders CONSTANT)
  Q_PROPERTY(QString language READ language NOTIFY appearanceChanged)
  Q_PROPERTY(double fontScale READ fontScale NOTIFY typographyChanged)
  Q_PROPERTY(QString fontFamily READ fontFamily NOTIFY typographyChanged)
  Q_PROPERTY(QStringList availableFonts READ availableFonts CONSTANT)
  Q_PROPERTY(QString lineSpacing READ lineSpacing NOTIFY typographyChanged)
  Q_PROPERTY(QString userDataDirectory READ userDataDirectory CONSTANT)
  Q_PROPERTY(QVariantList projectRows READ sidebarRows NOTIFY sidebarChanged)
  Q_PROPERTY(QAbstractItemModel* projectModel READ projectModel CONSTANT)
  Q_PROPERTY(QObject *sessionFiles READ sessionFiles CONSTANT)
  Q_PROPERTY(int sidebarWidth READ sidebarWidth NOTIFY layoutChanged)
  Q_PROPERTY(bool sidebarCollapsed READ sidebarCollapsed NOTIFY layoutChanged)
  Q_PROPERTY(bool showArchived READ showArchived NOTIFY chatChanged)
  Q_PROPERTY(QString greeting READ greeting NOTIFY chatChanged)
  Q_PROPERTY(int portrait READ portrait NOTIFY chatChanged)
  Q_PROPERTY(bool busy READ busy NOTIFY chatChanged)
  Q_PROPERTY(QString sessionBackend READ sessionBackend NOTIFY chatChanged)
  Q_PROPERTY(bool canChooseBackend READ canChooseBackend NOTIFY chatChanged)
  Q_PROPERTY(QObject *dshRuntime READ dshRuntimeService CONSTANT)
  Q_PROPERTY(bool dshOwnConfig READ dshOwnConfig NOTIFY chatChanged)
  Q_PROPERTY(QVariantList dshModelProviders READ dshModelProviders NOTIFY changed)
  Q_PROPERTY(QString dshCurrentModelValue READ dshCurrentModelValue NOTIFY changed)
  Q_PROPERTY(QString dshProviderName READ dshProviderName NOTIFY changed)
  Q_PROPERTY(QString dshModelName READ dshModelName NOTIFY changed)
  Q_PROPERTY(bool dangerousAllowed READ dangerousAllowed NOTIFY approvalChanged)
  Q_PROPERTY(bool canGrantDangerousApproval READ canGrantDangerousApproval NOTIFY approvalChanged)
  Q_PROPERTY(bool compactionAvailable READ compactionAvailable NOTIFY chatChanged)
  Q_PROPERTY(bool compacting READ compacting NOTIFY chatChanged)
  Q_PROPERTY(QVariantMap turnStatus READ turnStatus NOTIFY chatChanged)
  Q_PROPERTY(bool running READ running NOTIFY chatChanged)
  Q_PROPERTY(bool loading READ loading NOTIFY chatChanged)
  Q_PROPERTY(bool kernelBusy READ kernelBusy NOTIFY changed)
  Q_PROPERTY(QString lastSendError READ lastSendError NOTIFY changed)
  Q_PROPERTY(QString kernelStatus READ kernelStatus NOTIFY changed)
  Q_PROPERTY(QString kernelVersion READ kernelVersion NOTIFY changed)
  Q_PROPERTY(QString latestVersion READ latestVersion NOTIFY changed)
  Q_PROPERTY(QString activeSession READ activeSession NOTIFY chatChanged)
  Q_PROPERTY(QString conversationToken READ conversationToken NOTIFY viewChanged)
  Q_PROPERTY(QString sessionTitle READ sessionTitle NOTIFY chatChanged)
  Q_PROPERTY(QString workspaceName READ workspaceName NOTIFY changed)
  Q_PROPERTY(QString toolStatus READ toolStatus NOTIFY chatChanged)
  Q_PROPERTY(
      QString reasoningEffort READ reasoningEffort NOTIFY reasoningChanged)
  Q_PROPERTY(QStringList reasoningLevels READ reasoningLevels NOTIFY changed)
  Q_PROPERTY(QVariantMap modelGroup READ modelGroup NOTIFY modelGroupChanged)
  Q_PROPERTY(bool modelGroupSelected READ modelGroupSelected NOTIFY changed)
  Q_PROPERTY(QString reasoningDetectionState READ reasoningDetectionState NOTIFY reasoningDetectionChanged)
  Q_PROPERTY(QVariant reasoningOffSupported READ reasoningOffSupported NOTIFY reasoningDetectionChanged)
  Q_PROPERTY(QVariantList reasoningFormatOptions READ reasoningFormatOptions CONSTANT)
  Q_PROPERTY(
      QVariantList attachments READ attachments NOTIFY attachmentsChanged)
  Q_PROPERTY(QVariantList queuedMessages READ queuedMessages NOTIFY chatChanged)
  Q_PROPERTY(
      QVariantMap pendingApproval READ pendingApproval NOTIFY approvalChanged)
  Q_PROPERTY(QVariantMap agentResources READ agentResources NOTIFY changed)
  Q_PROPERTY(
      QVariantMap contextUsage READ contextUsage NOTIFY contextUsageChanged)
  Q_PROPERTY(QVariantMap networkRetry READ networkRetry NOTIFY retryChanged)
  Q_PROPERTY(double scrollPosition READ scrollPosition NOTIFY viewChanged)
  Q_PROPERTY(int scrollAnchor READ scrollAnchor NOTIFY viewChanged)
  Q_PROPERTY(bool webviewAvailable READ webviewAvailable CONSTANT)
  Q_PROPERTY(QObject *documentPreview READ documentPreview CONSTANT)
  Q_PROPERTY(QObject *subagents READ subagents CONSTANT)
  Q_PROPERTY(QObject *desktopPlugins READ desktopPlugins CONSTANT)
  Q_PROPERTY(bool followTail READ followTail NOTIFY viewChanged)
  Q_PROPERTY(bool serverRunning READ serverRunning NOTIFY changed)
  Q_PROPERTY(QVariantList proxyKeys READ proxyKeys NOTIFY proxyKeysChanged)
  Q_PROPERTY(QStringList proxyAddresses READ proxyAddresses NOTIFY changed)
public:
  QVariantList auxiliaryVisionModels() const;
  QVariantMap auxiliaryVision() const;
  QVariantMap generationConfig() const;
  Q_INVOKABLE bool saveAuxiliaryVision(QString raw);
  Q_INVOKABLE bool saveMultimodalSettings(QString raw);
  Q_INVOKABLE void setSessionCacheSize(int count);
  Q_INVOKABLE QVariantMap modelReasoningSettings(QString provider, QString alias) const;
  Q_INVOKABLE bool ensureReasoningDetection();
  Q_INVOKABLE bool ensureModelReasoningDetection(QString provider, QString alias);
  Q_INVOKABLE bool redetectModelReasoning(QString provider, QString alias);
  QString reasoningDetectionState() const;
  QVariant reasoningOffSupported() const;
  QVariantList reasoningFormatOptions() const;
  void cancelReasoningDetection(QString provider = {});
  void queueReasoningDetection(QString provider);
  void drainReasoningDetection();
  bool startReasoningDetection(QString provider, QString alias);
  explicit Backend(QString root, QString directory = {},
                   QObject *parent = nullptr);
  ~Backend() override;
  QString sessionBackend() const {return view->backend;}
  bool canChooseBackend() const {return view->id.isEmpty() && view->messages.isEmpty() && !view->busy();}
  QObject *dshRuntimeService() const {return dshRuntime;}
  bool dshOwnConfig() const;
  QVariantList dshModelProviders() const;
  QString dshCurrentModelValue() const;
  QString dshProviderName() const;
  QString dshModelName() const;
  Q_INVOKABLE bool setSessionBackend(QString backend);
  Q_INVOKABLE bool selectDshModel(QString value);
  bool dangerousAllowed() const { return view->dangerousAllowed; }
  bool canGrantDangerousApproval() const { return view->backend=="pi" && view->approval.value("method")=="confirm" && view->approval.value("dangerCategory").toInt()>=1 && view->approval.value("dangerCategory").toInt()<=7; }
  Q_INVOKABLE void grantDangerousApproval();
  Q_INVOKABLE void revokeDangerousApproval();
  Store store;
  QString root;
  int welcomePortraitCount = 1;
  bool webviewAvailable() const { return webviewConfiguration()["available"].toBool(); }
  Q_INVOKABLE QString normalizeWebUrl(QString raw) const;
  QObject *documentPreview() const { return documents; }
  QObject *subagents() const { return children; }
  QObject *desktopPlugins() const { return desktopExtensions; }
  QVariantMap config() const;
  QVariantList customThemes() const;
  QVariantMap themeStyle() const;
  QVariantMap characterStyle() const;
  QVariantList characterPacks() const;
  QStringList characterNames() const;
  QVariantMap characterConfiguration() const;
  void initCharacters();
  void refreshCharacters();
  Q_INVOKABLE bool configureCharacter(QString raw);
  Q_INVOKABLE bool importCharacter(QString url);
  Q_INVOKABLE bool selectCharacter(QString id);
  Q_INVOKABLE bool setCharacterEnabled(bool enabled);
  Q_INVOKABLE bool selectSubagentCharacter(int slot, QString id);
  QVariantList subagentCharacterPacks() const;
  QVariantList characterPacksFor(bool subagents) const;
  Q_INVOKABLE bool removeCharacter(QString id);
  Q_INVOKABLE bool exportCharacterSkill(QString url);
  Q_INVOKABLE bool importTheme(QString url);
  Q_INVOKABLE void removeTheme(QString id);
  Q_INVOKABLE void copyThemePrompt();
  QVariantList messages() const { return view->messages; }
  QVariantList displayMessages() const { return chat.rows; }
  QObject *messageModel() { return &chat; }
  QObject *providerPlugins() { return providers; }
  QObject *piManagement() { return management; }
  QObject *slashCommands() { return slash; }
  int messageCount() const { return view->messages.size(); }
  Q_INVOKABLE void showRequestDetails(QString id) { if(!requestReport(id).isEmpty())emit requestDetailsRequested(id); }
  Q_INVOKABLE bool saveDesktopSettings(QString raw);
  Q_INVOKABLE bool saveRequestHeaders(QString raw);
  QVariantList requestHeaders() const;
  Q_INVOKABLE bool openExternalHtml(QString path);
  Q_INVOKABLE void openWebPreview(QString url, QString title = {});
  QObject *sessionPreview() { return previewLoader; }
  QObject *chatSearch() { return conversationSearch; }
  QObject *appAbout() { return about; }
  QObject *loginStartup() { if(!loginSettings)loginSettings=new LoginStartupSettings(this);return loginSettings; }
  QString language() const {
    return store.data["ui"].toMap()["language"].toString();
  }
  double fontScale() const {
    return store.data["ui"].toMap().value("fontScale", 1.0).toDouble();
  }
  QString userDataDirectory() const { return store.directory; }
  Q_INVOKABLE void setLanguage(QString language);
  Q_INVOKABLE void setFontScale(double scale);
  QString fontFamily() const { return store.data["fontFamily"].toString(); }
  QStringList availableFonts() const;
  QString lineSpacing() const {return store.data["ui"].toMap().value("lineSpacing","standard").toString();}
  Q_INVOKABLE void setFontFamily(QString family);
  Q_INVOKABLE void setLineSpacing(QString spacing);
  Q_INVOKABLE bool setProviderProxy(QString id, QString mode, QString address);
  Q_INVOKABLE bool setProviderCertificate(QString id, QString caFile);
  Q_INVOKABLE bool setProviderNetwork(QString id, QString mode, QString address, QString caFile);
  Q_INVOKABLE QString requestReport(QString id) const;
  QVariantList projectRows() const;
  QVariantList sidebarRows() const { return sidebarModel.snapshot(); }
  QAbstractItemModel *projectModel() { return &sidebarModel; }
  QObject *sessionFiles() const { return files; }
  int sidebarWidth() const {
    return store.data["ui"].toMap().value("sidebarWidth", 244).toInt();
  }
  bool sidebarCollapsed() const {
    return store.data["ui"].toMap()["sidebarCollapsed"].toBool();
  }
  bool showArchived() const { return archived; }
  QString greeting() const { return view->greeting; }
  int portrait() const { return view->portrait; }
  bool busy() const { return view->busy(); }
  QVariantMap turnStatus() const {return sessionTurnStatus(view);}
  QVariantMap sessionTurnStatus(std::shared_ptr<Session> session) const;
  void finishTurn(std::shared_ptr<Session> session,bool failed=false);
  bool running() const { return view->phase == "running"; }
  bool loading() const {
    return view->phase == "loading" || view->phase == "working";
  }
  bool kernelBusy() const { return kernelUpdating || gatewayPort == 0; }
  QString kernelStatus() const { return kernelMessage; }
  QString kernelVersion() const;
  QString latestVersion() const { return latestKernel; }
  QString activeSession() const { return view->id; }
  QString conversationToken() const { return view->key; }
  QString sessionTitle() const { return view->title; }
  QString workspaceName() const {
    return QFileInfo(store.data["workspace"].toString()).fileName();
  }
  QString toolStatus() const { return view->status; }
  QVariantMap networkRetry() const { return view->networkRetry; }
  QString reasoningEffort() const { return view->reasoningEffort; }
  QStringList reasoningLevels() const { return reasoningLevelsFor(view); }
  QStringList reasoningLevelsFor(std::shared_ptr<Session> session) const;
  void reconcileReasoning(std::shared_ptr<Session> session);
  Q_INVOKABLE bool setReasoningEffort(QString value);
  QVariantList attachments() const { return view->attachments; }
  QVariantList queuedMessages() const;
  QVariantMap pendingApproval() const { return view->approval; }
  QVariantMap agentResources() const { return view->resources; }
  QVariantMap contextUsage() const { return view->usage; }
  double scrollPosition() const { return view->scrollY; }
  int scrollAnchor() const { return view->scrollIndex; }
  bool followTail() const { return view->followTail; }
  bool serverRunning() const { return publicRunning; }
  QVariantList proxyKeys() const;
  QStringList proxyAddresses() const;
  Q_INVOKABLE bool saveSidebarLayout(int width, bool collapsed);
  Q_INVOKABLE void saveViewport(int index, double offset, bool follow);
  Q_INVOKABLE void setConversationVisible(bool visible);
  Q_INVOKABLE void setDraft(QString text) { view->draft = text; }
  Q_INVOKABLE QVariantMap contextWindowSuggestion(QString name) {
    return U::contextSuggestion(name);
  }
  Q_INVOKABLE QVariantMap visionSuggestion(QString name) {
    return U::visionSuggestion(name);
  }
  Q_INVOKABLE void setTheme(QString theme);
  Q_INVOKABLE void copy(QString text);
  Q_INVOKABLE void setWorkspace(QString url);
  Q_INVOKABLE void openChatDirectory();
  Q_INVOKABLE void openChatboxPath(QString path, bool reveal);
  Q_INVOKABLE void copyChatboxFile(QString path);
  Q_INVOKABLE QVariantMap chatboxFileInfo(QString path);
  Q_INVOKABLE void attachChatboxFile(QString path);
  Q_INVOKABLE void attachChatboxUrl(QString url);
  Q_INVOKABLE void activateChatWindow();
  Q_INVOKABLE void toggleArchived();
  Q_INVOKABLE void togglePinned(QString kind, QString id);
  Q_INVOKABLE void archiveSession(QString id, bool archived);
  Q_INVOKABLE void archiveProject(QString id, bool archived);
  Q_INVOKABLE void removeProject(QString id);
  Q_INVOKABLE void openProject(QString id);
  Q_INVOKABLE void revealProject(QString id);
  Q_INVOKABLE void renameProject(QString id, QString title);
  Q_INVOKABLE void renameSession(QString id, QString title);
  Q_INVOKABLE void exportSession(QString id, QString url);
  Q_INVOKABLE void forkSessionById(QString id);
  Q_INVOKABLE void forkSession();
  Q_INVOKABLE void deleteSession(QString id);
  Q_INVOKABLE void toggleProject(QString id);
  Q_INVOKABLE void dropProjects(QString urls, QString project = {});
  Q_PROPERTY(bool selectionAttachmentBusy READ selectionAttachmentBusy NOTIFY attachmentsChanged)
  bool selectionAttachmentBusy() const { return selectionPreparing; }
  Q_INVOKABLE void attachChatSelection(QString range);
  Q_INVOKABLE bool addAttachments(QString urls);
  Q_INVOKABLE bool pasteAttachments();
  Q_INVOKABLE void removeAttachment(QString id);
  Q_INVOKABLE void newSession();
  Q_INVOKABLE void openSession(QString id);
  Q_INVOKABLE void send(QString text);
  Q_INVOKABLE void steer(QString text);
  Q_INVOKABLE void editQueued(QString id);
  Q_INVOKABLE void steerQueued(QString id);
  Q_INVOKABLE void removeQueued(QString id);
  Q_INVOKABLE void stop();
  Q_INVOKABLE void compactSession();
  Q_INVOKABLE void setToolPermissionMode(QString mode);
  bool compactionAvailable() const {return view->backend=="pi" && !view->id.isEmpty() && !view->file.isEmpty() && !view->model.isEmpty() && !kernelBusy();}
  bool compacting() const {return view->compactionRunning || (view->busy() && view->action=="compact");}
  Q_INVOKABLE void selectModel(QString provider, QString model);
  Q_INVOKABLE void selectModelGroup();
  Q_INVOKABLE bool saveModelGroup(bool enabled, QString members);
  QVariantMap modelGroup() const;
  bool modelGroupSelected() const;
  QVariantList commonProviders() const;
  Q_INVOKABLE bool addCommonProvider(QString preset, QString key, QString alias,
                                     QString region = "cn");
  Q_INVOKABLE bool saveProvider(QString id, QString name, QString api,
                                QString url, QString key, QString models);
  Q_INVOKABLE void removeProvider(QString id);
  Q_INVOKABLE bool saveMappings(QString raw);
  Q_INVOKABLE void saveAgent(QString raw);
  Q_INVOKABLE void openPiFolder(QString kind);
  Q_INVOKABLE void openPiGithub();
  Q_INVOKABLE QString readMcp(QString scope);
  Q_INVOKABLE QString mcpConfigPath(QString scope);
  Q_INVOKABLE void saveMcp(QString scope, QString raw);
  Q_INVOKABLE void reconnectMcp(QString name);
  Q_INVOKABLE void pollCapabilities();
  Q_INVOKABLE void loadCapabilities();
  Q_INVOKABLE void refreshAgent();
  Q_INVOKABLE void respondApproval(bool allowed);
  Q_INVOKABLE void respondPiDialog(QString value);
  Q_INVOKABLE void checkKernel();
  Q_INVOKABLE void updateKernel();
  Q_INVOKABLE bool saveServer(int port, bool openai, bool anthropic,
                              bool lan = false);
  Q_INVOKABLE void toggleServer();
  Q_INVOKABLE void refreshProxyAddresses() { emit changed(); }
  Q_INVOKABLE QString generateProxyKey();
  Q_INVOKABLE QVariantMap takeCreatedProxyKey();
  Q_INVOKABLE bool saveProxyKey(QString id, QString name, QString value);
  Q_INVOKABLE void setProxyKeyEnabled(QString id, bool enabled);
  Q_INVOKABLE void revokeProxyKey(QString id);
  void loadNativeIndex();
  void close();
  void injectDemo();
  Q_INVOKABLE QVariantMap umekoRequest(QVariantMap request, QString callerKey = {}, bool queue = true, QString jobId = {});
  QString lastSendError() const { return sendError; }
  void gatewayWrite(QVariantMap payload);
  void configureGateway();
  void repairSelection();
  QVariantMap provider(QString id) const;
  bool modelsBusy(QString id = {}) const;
  QString agentDir() const;
  QString releaseDir() const { return release; }
  QVariantList modelCatalog() const;
  void invalidate();
  void notify();
signals:
  void modelGroupChanged();
  void reasoningDetectionChanged();
  void appearanceChanged();
  void typographyChanged();
  void changed();
  void chatChanged();
  void transcriptChanged();
  void viewChanged();
  void sidebarChanged();
  void layoutChanged();
  void toast(QString message);
  void webRequested(QString url, QString title);
  void documentRequested(QString path, QString title, QString kind);
  void taskFinished(QString session, QString title, bool success, bool longRunning);
  void approvalChanged();
  void attachmentsChanged();
  void contextUsageChanged();
  void reasoningChanged();
  void retryChanged();
  void desktopSettingsChanged();
  void requestDetailsRequested(QString id);
  void widgetDocumentRequested(QString path, QString title, QString kind, QString widget);
  void proxyKeysChanged();
  void editorText(QString text);

private:
  friend class DshRuntime;
  friend class SessionFiles;
  SessionFiles *files = nullptr;
  DshRuntime *dshRuntime=nullptr;
  QTimer dshSaveTimer;
  QSet<QString> dshDirty;
  QFuture<void> dshWriter;
  void flushDsh();
  void saveDsh(std::shared_ptr<Session> session);
  bool commandDsh(std::shared_ptr<Session> session,QString action,QVariantMap values);
  void sendDsh(QString text,bool steering);
  void promptDsh(std::shared_ptr<Session> session,QString text);
  bool dshEvent(std::shared_ptr<Session> session,QVariantMap event);
  QVariantList dshSelection(std::shared_ptr<Session> session) const;
  void switchDshConfig(std::shared_ptr<Session> session);
  LoginStartupSettings *loginSettings=nullptr;
  QHash<QString,QPointer<QProcess>> reasoningJobs;
  QTimer reasoningQueue;
  friend class Providers;
  QVariantMap characterDefaults, characterOptions, characterConfig, resolvedCharacter;
  friend class Skills;
  friend class SlashCommands;
  friend class PiManagement;
  friend class AppAbout;
  friend class SessionPreview;
  friend class ConversationSearch;
  friend class Subagents;
  friend class DesktopPlugins;
  friend class WidgetHost;
  QVariantMap confirmedWidgetInstall(QVariantMap arguments, QString callerKey);
  QVariantMap umekoRequestImpl(QVariantMap request, QString callerKey, bool queue, QString jobId, bool widgetInstall);
  friend class WidgetChannel;
  friend class DesktopPet;
  friend class PetAssistant;
  friend class GlobalAgents;
  quint64 selectionEpoch = 0;
  bool selectionPreparing = false;
  ChatModel chat;
  SidebarModel sidebarModel;
  Providers *providers;
  PiManagement *management;
  Skills *skills = nullptr;
  SlashCommands *slash;
  AppAbout *about;
  SessionPreview *previewLoader;
  ConversationSearch *conversationSearch;
  DocumentPreview *documents;
  Subagents *children;
  DesktopPlugins *desktopExtensions;
  std::shared_ptr<Session> view;
  QHash<QString, std::shared_ptr<Session>> records, drafts;
  QList<QString> lru;
  QVariantList sessionIndex;
  QSet<QString> collapsed;
  bool archived = false, chatVisible = true, closing = false,
       kernelUpdating = false, publicRunning = false, switchingView = false;
  QString release, kernelMessage = "就绪", latestKernel, privateToken;
  QVariantMap controlOperations, controlJobs;
  QStringList controlJobOrder;
  QString controlDispatch, sendError;
  QHash<QString, QString> controlWorkJobs, controlNativeWork, controlAboutWork;
  QHash<QString, QSet<QString>> controlPending;
  QString newControlJob(QString operation, QString status);
  QString beginControlWork();
  void endControlWork(QString token, QVariantMap result);
  void finishControlJob(QString id, QVariantMap result);
  QTimer controlTimer;
  void initUmekoControl();
  QVariantList umekoSessions() const;
  bool umekoBlocked(QVariantMap spec, QVariantMap args, std::shared_ptr<Session> caller) const;
  QVariantMap queueUmeko(QString operation, QVariantMap args, QString caller);
  QProcess *gateway = nullptr;
  QByteArray gatewayBuffer;
  int gatewayPort = 0;
  QVariantMap createdKey;
  QTimer streaming;
  QTimer appearanceSave, sidebarRefresh;
  std::shared_ptr<Session> fresh(QString workspace = {}, bool ordinaryChat = true);
  QVariantMap modelGroupDescriptor() const;
  QVariantMap gatewayModelGroup() const;
  void rememberModelSelection(const std::shared_ptr<Session> &session);
  bool repairModelGroupSelection(const std::shared_ptr<Session> &session);
  std::shared_ptr<Session> findSession(QString id);
  QVariantMap ensureProject(QString path, bool reopen = false);
  void activate(std::shared_ptr<Session> session);
  void trimPool();
  void retire(std::shared_ptr<Session> session);
  void indexSession(std::shared_ptr<Session> session);
  void markRead(std::shared_ptr<Session> session);
  void gatewayStart();
  void gatewayEvent(QVariantMap event);
  void writePi(std::shared_ptr<Session> session, QVariantMap payload);
  bool command(std::shared_ptr<Session> session, QString action,
               QVariantMap values = {});
  void event(std::shared_ptr<Session> session, QVariantMap payload);
  void sendText(QString text, bool steering);
  void sessionInfo(std::shared_ptr<Session> session, QVariantMap info);
  void restoreQueued(std::shared_ptr<Session> session, QStringList texts,
                     QVariantList images = {});
  void saveSessions();
  QVariantMap metadata(QString id) const;
  void setMetadata(QString id, QVariantMap values);
  void operateSession(QString id, QVariantMap action);
};
