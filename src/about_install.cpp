#include "backend.hpp"

void AppAbout::cancelUpdate() {
  if (m_downloadProcess && downloadActive()) {
    if (m_downloadProcess->state() == QProcess::NotRunning) {
      m_downloadProcess->deleteLater(); m_downloadProcess.clear();
      m_download["state"] = "paused"; m_download["message"] = "下载已暂停，进度已保存";
      emit changed(); return;
    }
    m_downloadProcess->write("pause\n");
    const QPointer<QProcess> process = m_downloadProcess;
    QTimer::singleShot(3000, this, [process] { if(process && process->state()!=QProcess::NotRunning) process->kill(); });
  }
}
void AppAbout::installUpdate() {
  if (m_busy || m_download["state"] != "ready") return;
  const auto cache = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + "/updates/" + U::uuid();
  QDir().mkpath(cache);
  auto directory = QCoreApplication::applicationDirPath();
#ifdef Q_OS_MACOS
  directory = U::cleanPath(directory + "/../..");
  const QString payload = "Umeko.app", resources = "Contents/Frameworks", previousResources = "Contents/Resources";
  const QString targetExecutable = "Contents/MacOS/Umeko";
#else
  const QString payload = "Umeko", resources = "_internal", previousResources;
#ifdef Q_OS_WIN
  const QString targetExecutable = "Umeko.exe";
#else
  const QString targetExecutable = "Umeko";
#endif
#endif
  const auto override = qEnvironmentVariable("UMEKO_PYTHON_DATA_DIR");
  const auto anchor = override.isEmpty() ? QDir::homePath() + "/.umeko/desktop" : override;
  updateJob = {{"repo", "umeko-desktop"}, {"version", m_download["version"]},
    {"archive", m_download["path"]}, {"archiveName", m_download["name"]}, {"sha256", m_download["sha256"]},
    {"cache", cache}, {"installDir", directory}, {"executable", QCoreApplication::applicationFilePath()},
    {"sourceResourceRelative", previousResources}, {"resourceRelative", resources},
    {"payloadRelative", payload}, {"parentPid", QCoreApplication::applicationPid()},
    {"restartArgs", QStringList{"--data-dir", b->userDataDirectory()}}, {"language", b->language()},
    {"cppMigration", true}, {"profileDir", b->userDataDirectory()}, {"pythonProfileAnchor", anchor},
    {"pythonProfileOverride", override}, {"targetExecutable", targetExecutable}};
  updateJobFile = cache + "/job.json";
  if (!U::writeJson(updateJobFile, updateJob)) {
    m_installation = {{"state", "error"}, {"message", "无法保存安装任务"}}; emit changed(); return;
  }
  runUpdate();
}
void AppAbout::runUpdate() {
  m_busy = true;
  m_installation = {{"state", "preparing"}, {"message", "正在准备独立安装器…"}};
  emit changed();
  auto process = new QProcess(this);
  auto buffer = std::make_shared<QByteArray>();
  connect(process, &QProcess::readyReadStandardOutput, this, [this,process,buffer] {
    *buffer += process->readAllStandardOutput();
    while (buffer->contains('\n')) {
      auto at = buffer->indexOf('\n');
      auto value = QJsonDocument::fromJson(buffer->left(at)).toVariant().toMap(); buffer->remove(0,at+1);
      if (!value.isEmpty()) {m_installation = value; emit changed();}
    }
  });
  connect(process, &QProcess::errorOccurred, this, [this,process](QProcess::ProcessError error) {
    m_busy = false; m_installation = {{"state", "error"}, {"message", "更新引擎启动失败：" + process->errorString()}}; emit changed();
    if (error == QProcess::FailedToStart) process->deleteLater();
  });
  connect(process, &QProcess::finished, this, [this,process](int code, QProcess::ExitStatus exit) {
    process->deleteLater();
    if (code || exit != QProcess::NormalExit || m_installation["state"] != "prepared") {
      if (m_installation["state"] != "error") m_installation = {{"state", "error"}, {"message", "安装准备中断，请重试。"}};
      m_busy = false; emit changed(); return;
    }
    launchInstaller(m_installation["helperExe"].toString());
  });
  process->setProcessEnvironment(U::environment()); U::hideConsole(process);
  process->start(U::node(), {b->root + "/runtime/update-engine.mjs", "prepare", updateJobFile});
}
void AppAbout::launchInstaller(QString executable) {
  QProcess helper;
  helper.setProgram(executable); helper.setArguments({"--install-update", updateJobFile});
  helper.setWorkingDirectory(U::processDirectory(QFileInfo(executable).absolutePath())); helper.setProcessEnvironment(U::environment());
  if (!helper.startDetached()) {
    m_busy = false; m_installation = {{"state", "error"}, {"message", "独立安装器启动失败，当前程序保持运行。"}}; emit changed(); return;
  }
  auto timer = new QTimer(this); auto elapsed = std::make_shared<QElapsedTimer>(); elapsed->start();
  connect(timer, &QTimer::timeout, this, [this,timer,elapsed] {
    if (QFileInfo::exists(updateJobFile + ".failure")) {
      timer->stop(); timer->deleteLater(); m_busy = false;
      m_installation = U::readJson(updateJobFile + ".failure", QVariantMap{}).toMap();
      emit changed();
    } else if (QFileInfo::exists(updateJobFile + ".ready")) {
      timer->stop(); timer->deleteLater();
      if (!U::writeJson(updateJobFile + ".commit", QVariantMap{{"confirmed", true}})) {
        m_busy = false; m_installation = {{"state", "error"}, {"message", "无法确认安装交接，当前程序保持运行。"}}; emit changed(); return;
      }
      b->close(); QCoreApplication::quit();
    } else if (elapsed->elapsed() > 30000) {
      timer->stop(); timer->deleteLater(); m_busy = false;
      U::writeJson(updateJobFile + ".cancel", QVariantMap{{"cancelled", true}});
      m_installation = {{"state", "error"}, {"message", "安装器未能就绪，当前程序保持运行。"}}; emit changed();
    }
  });
  timer->start(150);
}
