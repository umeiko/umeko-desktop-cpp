#include "update.hpp"
#include <QDesktopServices>
#include <QGuiApplication>
#include <QSettings>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

int runUpdateProcessHelper(const QString &parentPid) {
#ifdef Q_OS_WIN
  const auto send = [](const QJsonObject &value) {
    const auto bytes = QJsonDocument(value).toJson(QJsonDocument::Compact) + '\n';
    DWORD written = 0;
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), bytes.constData(), DWORD(bytes.size()), &written, nullptr);
  };
  bool valid = false;
  const auto pid = parentPid.toUInt(&valid);
  if (!valid || !pid) {
    send({{"state","error"},{"message","Invalid update parent PID"}});
    return 1;
  }
  const auto parent = OpenProcess(SYNCHRONIZE, FALSE, pid);
  if (!parent && GetLastError() != ERROR_INVALID_PARAMETER) {
    send({{"state","error"},{"message","Could not open the update parent process"}});
    return 1;
  }
  send({{"state","ready"}});
  QByteArray line;
  char ch;
  DWORD size = 0;
  while (ReadFile(GetStdHandle(STD_INPUT_HANDLE), &ch, 1, &size, nullptr) && size) {
    if (ch != '\n') {
      if (line.size() >= 16384) break;
      line += ch;
      continue;
    }
    const auto request = QJsonDocument::fromJson(line).object();
    line.clear();
    if (request["command"] == "wait") {
      const auto timeout = DWORD(qBound(0, request["timeout"].toInt(), 120000));
      const auto result = parent ? WaitForSingleObject(parent, timeout) : WAIT_OBJECT_0;
      if (result == WAIT_FAILED) send({{"state","error"},{"message","Could not wait for the update parent"}});
      else send({{"state",result == WAIT_OBJECT_0 ? "exited" : "timeout"}});
    } else if (request["command"] == "blockers") {
      send({{"state","blockers"},{"names",QJsonArray{}}});
    }
  }
  if (parent) CloseHandle(parent);
  return 0;
#else
  Q_UNUSED(parentPid);
  return 1;
#endif
}

UpdateInstaller::UpdateInstaller(QString file, QString root, QObject *parent)
    : QObject(parent), jobFile(file), resourceRoot(root), process(this) {
  job = U::readJson(jobFile, QVariantMap{}).toMap();
  deleteArchive = QSettings("Umeko", "UpdateInstaller").value("deletePackageAfterInstall", false).toBool();
  connect(&process, &QProcess::readyReadStandardOutput, this, &UpdateInstaller::consume);
  connect(&process, &QProcess::errorOccurred, this, [this] {
    m_status = {{"state", "error"}, {"message", "安装引擎启动失败：" + process.errorString()}};
    emit changed();
  });
  connect(&process, &QProcess::finished, this, [this](int code, QProcess::ExitStatus exit) {
    consume();
    profileLock.reset();
    locationLock.reset();
    if (!terminalStatus.isEmpty()) {m_status = terminalStatus; emit changed();}
    if ((code || exit != QProcess::NormalExit || terminalStatus.isEmpty()) && m_status["state"] != "error") {
      m_status = {{"state", "error"}, {"message", "安装中断。旧版本备份和安装日志已保留。"}};
      emit changed();
    }
    if (closing) QCoreApplication::quit();
  });
}

bool UpdateInstaller::lockPythonProfile() {
  const auto rawAnchor = job["pythonProfileAnchor"].toString();
  if (!QDir::isAbsolutePath(rawAnchor)) return false;
  const auto anchor = U::cleanPath(rawAnchor);
  const auto parent = QFileInfo(anchor).absolutePath();
  if (!QDir().mkpath(parent)) return false;
  locationLock = std::make_unique<QLockFile>(parent + "/." + QFileInfo(anchor).fileName() + ".data-migration.lock");
  locationLock->setStaleLockTime(0);
  if (!locationLock->tryLock(0)) return false;

  auto profile = anchor;
  const auto pointer = QFileInfo(anchor + "/data-location.json");
  if (pointer.isSymLink()) return false;
  if (pointer.isFile()) {
    const auto marker = U::readJson(pointer.filePath(), QVariantMap{}).toMap();
    const auto directory = marker["directory"].toString();
    if (!QDir::isAbsolutePath(directory) || !QFileInfo(directory).isDir() || U::cleanPath(directory) == anchor) return false;
    profile = U::cleanPath(directory);
    const auto identityFile = QFileInfo(profile + "/.umeko-profile.json");
    if (!identityFile.isFile() || identityFile.isSymLink()) return false;
    const auto identity = U::readJson(identityFile.filePath(), QVariantMap{}).toMap();
    const auto id = marker["id"].toString();
    if (marker["version"].toInt() != 1 || identity["version"].toInt() != 1 || identity["id"].toString() != id ||
        !QRegularExpression("^[0-9a-f]{32}$").match(id).hasMatch() || !QFileInfo::exists(profile + "/settings.json"))
      return false;
  } else if (!QFileInfo::exists(anchor) && job["pythonProfileOverride"].toString().isEmpty()) {
    // Python will move its legacy profile to the default location on startup.
#ifdef Q_OS_WIN
    const auto legacy = QDir(qEnvironmentVariable("LOCALAPPDATA", QDir::homePath())).filePath("Umeko");
#elif defined(Q_OS_MACOS)
    const auto legacy = QDir::homePath() + "/Library/Application Support/Umeko";
#else
    const auto legacy = QDir(qEnvironmentVariable("XDG_DATA_HOME", QDir::homePath() + "/.local/share")).filePath("umeko");
#endif
    if (QFileInfo(legacy + "/settings.json").isFile()) profile = U::cleanPath(legacy);
  }
  const auto source = U::cleanPath(job["profileDir"].toString());
  const auto install = U::cleanPath(job["installDir"].toString());
#ifdef Q_OS_WIN
  constexpr auto sensitivity = Qt::CaseInsensitive;
#else
  constexpr auto sensitivity = Qt::CaseSensitive;
#endif
  for (const auto &other : {source, install}) {
    if (profile.compare(other, sensitivity) == 0 || profile.startsWith(other + "/", sensitivity) ||
        other.startsWith(profile + "/", sensitivity)) return false;
  }
  if (!QDir().mkpath(profile)) return false;
  profileLock = std::make_unique<QLockFile>(profile + "/desktop-instance.lock");
  profileLock->setStaleLockTime(0);
  if (!profileLock->tryLock(0)) return false;
  job["targetProfileDir"] = profile;
#ifdef Q_OS_WIN
  const auto python = resourceRoot + "/runtime/python/python.exe";
  if (QFileInfo(python).isFile() && QFileInfo::exists(resourceRoot + "/app/update_windows.py"))
    job["pythonGuard"] = python;
#endif
  return U::writeJson(jobFile, job);
}
void UpdateInstaller::consume() {
  buffer += process.readAllStandardOutput();
  while (buffer.contains('\n')) {
    const auto at = buffer.indexOf('\n');
    const auto value = QJsonDocument::fromJson(buffer.left(at)).toVariant().toMap();
    buffer.remove(0, at + 1);
    if (value.isEmpty()) continue;

    m_status = value;
    if (value["state"] == "complete" || value["state"] == "error") {
      terminalStatus = value;
      m_status["state"] = "finishing";
      m_status["message"] = "正在完成安装…";
    }
    if (value["state"] == "waiting" && !U::writeJson(jobFile + ".ready", QVariantMap{{"pid", QCoreApplication::applicationPid()}})) {
      process.kill();
      m_status = {{"state", "error"}, {"message", "无法创建安装器启动信号"}};
    }
    emit changed();
  }
}
void UpdateInstaller::begin() {
  if (job.isEmpty()) {
    m_status = {{"state", "error"}, {"message", "无法读取安装任务或创建启动信号"}};
    emit changed(); return;
  }
  if (migration() && !lockPythonProfile()) {
    profileLock.reset();
    locationLock.reset();
    m_status = {{"state","error"},{"message",language() == "en" ?
      "The Python data folder is unavailable or in use. Close any running Python edition and retry." :
      "Python 版数据目录不可用或正在使用。请退出正在运行的 Python 版后重试。"}};
    U::writeJson(jobFile + ".failure", m_status);
    emit changed();
    return;
  }
  process.setProcessEnvironment(U::environment());
  U::hideConsole(&process);
  process.start(U::node(), {resourceRoot + "/runtime/update-engine.mjs", "install", jobFile, "--interactive"});
}
void UpdateInstaller::retry() {
  if (m_status["state"] != "blocked" || process.state() != QProcess::Running) return;
  m_status = {{"state", "installing"}, {"progress", 0.9}};
  emit changed();
  if (process.write("retry\n") < 0) process.closeWriteChannel();
}
bool UpdateInstaller::canReturn() const {
  return m_status["state"] == "error" && QFileInfo::exists(jobFile + ".commit") &&
         QFileInfo(job["executable"].toString()).isFile();
}
bool UpdateInstaller::prepareClose() { return true; }
void UpdateInstaller::setDeleteArchiveOnExit(bool enabled) {
  if (deleteArchive == enabled) return;
  deleteArchive = enabled;
  QSettings("Umeko", "UpdateInstaller").setValue("deletePackageAfterInstall", enabled);
  emit changed();
}
void UpdateInstaller::revealArchive() {
  if (hasArchive()) QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(job["archive"].toString()).absolutePath()));
}
void UpdateInstaller::stopBlockers() {
  if (m_status["state"] == "blocked" && m_status["canStopBlockers"].toBool())
    process.write("stop-blockers\n");
}
void UpdateInstaller::finish() {
  if (m_status["state"] == "blocked") {
    closing = true;
    m_status = {{"state", "finishing"}, {"progress", -1}};
    emit changed();
    process.closeWriteChannel();
    return;
  }
  const bool completed = m_status["state"] == "complete";
  if (!completed && !canReturn()) {
    if (m_status["state"] == "error") QCoreApplication::quit();
    return;
  }
  auto executable = job["executable"].toString();
  QStringList arguments;
  for (auto v : job["restartArgs"].toList()) arguments << v.toString();
  auto environment = U::environment();
  if (completed && migration()) {
    executable = QDir(job["installDir"].toString()).filePath(job["targetExecutable"].toString());
    arguments.clear();
    for (const auto &name : {"UMEKO_DATA_DIR","UMEKO_CPP_DATA_DIR","QT_PLUGIN_PATH","QML_IMPORT_PATH","QML2_IMPORT_PATH"})
      environment.remove(name);
    const auto override = job["pythonProfileOverride"].toString();
    if (!override.isEmpty()) environment.insert("UMEKO_DATA_DIR", override);
  }
  QProcess launch;
  launch.setProgram(executable); launch.setArguments(arguments);
  launch.setWorkingDirectory(U::processDirectory(job["installDir"].toString()));
  launch.setProcessEnvironment(environment);
  if (launch.startDetached()) {
    if (completed && deleteArchive && hasArchive()) {
      // The check is scoped to the verified archive for this job.
      QProcess cleaner;
      cleaner.setProgram(U::node());
      cleaner.setArguments({resourceRoot + "/runtime/update-engine.mjs", "delete-installed-archive", jobFile});
      cleaner.setWorkingDirectory(QFileInfo(jobFile).absolutePath());
      cleaner.setProcessEnvironment(U::environment());
      U::hideConsole(&cleaner);
      cleaner.startDetached();
    }
    QCoreApplication::quit();
  }
  else { m_status["launchError"] = (language() == "en" ? "Launch failed. Retry or open: " : "启动失败，请重试或从安装目录手动启动：") + executable; emit changed(); }
}
