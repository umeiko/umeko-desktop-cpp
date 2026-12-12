#pragma once
#include "common.hpp"
#include <QLockFile>

int runUpdateProcessHelper(const QString &parentPid);

// The detached installer starts without constructing Backend or any agents.
class UpdateInstaller : public QObject {
  Q_OBJECT
  Q_PROPERTY(QVariantMap status READ status NOTIFY changed)
  Q_PROPERTY(QString language READ language CONSTANT)
  Q_PROPERTY(bool migration READ migration CONSTANT)
  Q_PROPERTY(bool hasArchive READ hasArchive CONSTANT)
  Q_PROPERTY(bool canReturn READ canReturn NOTIFY changed)
  Q_PROPERTY(bool deleteArchiveOnExit READ deleteArchiveOnExit NOTIFY changed)
public:
  explicit UpdateInstaller(QString jobFile, QString resourceRoot, QObject *parent = nullptr);
  QVariantMap status() const { return m_status; }
  QString language() const { return job.value("language", "zh").toString(); }
  bool migration() const { return job["cppMigration"].toBool(); }
  bool hasArchive() const { return !job["archive"].toString().isEmpty(); }
  bool canReturn() const;
  bool deleteArchiveOnExit() const { return deleteArchive; }
  void begin();
  Q_INVOKABLE bool prepareClose();
  Q_INVOKABLE void setDeleteArchiveOnExit(bool enabled);
  Q_INVOKABLE void revealArchive();
  Q_INVOKABLE void stopBlockers();
  Q_INVOKABLE void retry();
  Q_INVOKABLE void finish();
signals:
  void changed();
private:
  void consume();
  bool lockPythonProfile();
  QString jobFile, resourceRoot;
  QVariantMap job, terminalStatus, m_status{{"state", "waiting"}, {"message", "正在准备安装…"}, {"progress", -1}};
  QProcess process;
  QByteArray buffer;
  bool closing = false;
  bool deleteArchive = false;
  std::unique_ptr<QLockFile> locationLock, profileLock;
};
