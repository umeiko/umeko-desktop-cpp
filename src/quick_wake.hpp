#pragma once

#include <QObject>
#include <QSet>
#include <memory>
#include <optional>

class QWindow;

class DoubleAlt {
public:
  void interrupt() {
    pressed.reset();
    first.reset();
    paired = false;
  }

  bool alt(int key, bool down, quint32 time, bool modified = false) {
    if (modified)
      interrupt();
    if (down) {
      if (held.contains(key))
        return false;
      held.insert(key);
      if (held.size() > 1) {
        interrupt();
        return false;
      }
      if (!modified) {
        pressed = time;
        paired = first && time - *first <= 350;
      }
      return false;
    }
    if (!held.remove(key) || !held.isEmpty()) {
      interrupt();
      return false;
    }
    const bool tap = pressed && time - *pressed <= 300;
    const bool activate = tap && paired;
    interrupt();
    if (tap && !activate)
      first = time;
    return activate;
  }

private:
  QSet<int> held;
  bool paired = false;
  std::optional<quint32> pressed, first;
};

class QuickWake : public QObject {
  Q_OBJECT
  Q_PROPERTY(QString state READ state NOTIFY stateChanged)
public:
  QuickWake();
  ~QuickWake() override;
  QString state() const { return status; }
  void setEnabled(bool value);
  void activate(QWindow *window, quint32 timestamp);
  Q_INVOKABLE void requestPermission();

signals:
  void stateChanged();
  void wakeRequested(quint32 timestamp);

private:
  struct Listener;
  std::unique_ptr<Listener> listener;
  bool enabled = false;
  QString status = QStringLiteral("disabled");
  void refresh();
};
