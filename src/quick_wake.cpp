#include "quick_wake.hpp"
#include <QAbstractNativeEventFilter>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QGuiApplication>
#include <QMetaObject>
#include <QSocketNotifier>
#include <QUrl>
#include <QWindow>
#include <algorithm>
#include <array>

#if defined(Q_OS_WIN)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(Q_OS_MACOS)
#import <AppKit/AppKit.h>
#include <CoreGraphics/CoreGraphics.h>
#include <IOKit/hidsystem/IOLLEvent.h>
#elif defined(Q_OS_LINUX)
#include <X11/Xlib.h>
#include <X11/extensions/XInput2.h>
#include <X11/keysym.h>
#endif

struct QuickWake::Listener : QAbstractNativeEventFilter {
  explicit Listener(QuickWake &owner) : service(owner) {}
  ~Listener() override;
  bool start();
  void activate(QWindow *window, quint32 time);
  bool nativeEventFilter(const QByteArray &type, void *message, qintptr *result) override;

  void alt(int key, bool down, quint32 time, bool modified = false) {
    if (!gesture.alt(key, down, time, modified))
      return;
    // Showing a window can dispatch native events. Finish this input event first.
    QMetaObject::invokeMethod(&service, [owner = &service, time] {
      if (owner->enabled)
        emit owner->wakeRequested(time);
    }, Qt::QueuedConnection);
  }

  QuickWake &service;
  DoubleAlt gesture;
#if defined(Q_OS_WIN)
  QWindow receiver;
  bool registered = false;
#elif defined(Q_OS_MACOS)
  CFMachPortRef tap = nullptr;
  CFRunLoopSourceRef source = nullptr;
  static CGEventRef event(CGEventTapProxy, CGEventType type, CGEventRef value, void *context);
#elif defined(Q_OS_LINUX)
  Display *display = nullptr;
  int opcode = 0;
  std::array<KeyCode, 2> altKeys{};
  std::array<KeyCode, 11> modifiers{};
  std::unique_ptr<QSocketNotifier> notifier;
  void drain();
#endif
};

QuickWake::QuickWake() {
#ifdef Q_OS_MACOS
  connect(qGuiApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
    if (state == Qt::ApplicationActive && enabled && !listener)
      refresh();
  });
#endif
}
QuickWake::~QuickWake() = default;

void QuickWake::setEnabled(bool value) {
  if (enabled == value)
    return;
  enabled = value;
  refresh();
}

void QuickWake::refresh() {
  QString next = QStringLiteral("unavailable");
  if (!enabled) {
    listener.reset();
    next = QStringLiteral("disabled");
  }
#ifdef Q_OS_LINUX
  else if (QGuiApplication::platformName().startsWith("wayland") ||
           qEnvironmentVariable("XDG_SESSION_TYPE").compare("wayland", Qt::CaseInsensitive) == 0)
    next = QStringLiteral("wayland");
#endif
#ifdef Q_OS_MACOS
  else if (QGuiApplication::platformName() == "cocoa" && !CGPreflightListenEventAccess())
    next = QStringLiteral("permission");
#endif
  else {
    if (!listener) {
      auto candidate = std::make_unique<Listener>(*this);
      if (candidate->start())
        listener = std::move(candidate);
    }
    if (listener)
      next = QStringLiteral("ready");
  }
  if (status != next) {
    status = next;
    emit stateChanged();
  }
}

void QuickWake::requestPermission() {
#ifdef Q_OS_MACOS
  if (enabled && status == "permission") {
    if (!CGRequestListenEventAccess())
      QDesktopServices::openUrl(QUrl("x-apple.systempreferences:com.apple.preference.security?Privacy_ListenEvent"));
    refresh();
  }
#endif
}

void QuickWake::activate(QWindow *window, quint32 timestamp) {
  if (listener && window && window->isVisible())
    listener->activate(window, timestamp);
}

bool QuickWake::Listener::start() {
#if defined(Q_OS_WIN)
  if (QGuiApplication::platformName() != "windows")
    return false;
  receiver.setFlags(Qt::Tool);
  receiver.create();
  const RAWINPUTDEVICE device{0x01, 0x06, RIDEV_INPUTSINK, reinterpret_cast<HWND>(receiver.winId())};
  registered = RegisterRawInputDevices(&device, 1, sizeof(device));
  if (registered)
    qApp->installNativeEventFilter(this);
  return registered;
#elif defined(Q_OS_MACOS)
  if (QGuiApplication::platformName() != "cocoa")
    return false;
  const auto mask = CGEventMaskBit(kCGEventFlagsChanged) | CGEventMaskBit(kCGEventKeyDown) |
                    CGEventMaskBit(kCGEventLeftMouseDown) | CGEventMaskBit(kCGEventRightMouseDown) |
                    CGEventMaskBit(kCGEventOtherMouseDown);
  tap = CGEventTapCreate(kCGSessionEventTap, kCGHeadInsertEventTap, kCGEventTapOptionListenOnly,
                         mask, &Listener::event, this);
  if (!tap)
    return false;
  source = CFMachPortCreateRunLoopSource(kCFAllocatorDefault, tap, 0);
  if (!source)
    return false;
  CFRunLoopAddSource(CFRunLoopGetMain(), source, kCFRunLoopCommonModes);
  return true;
#elif defined(Q_OS_LINUX)
  if (QGuiApplication::platformName() != "xcb")
    return false;
  display = XOpenDisplay(nullptr);
  if (!display)
    return false;
  int eventBase, errorBase, major = 2, minor = 2;
  if (!XQueryExtension(display, "XInputExtension", &opcode, &eventBase, &errorBase) ||
      XIQueryVersion(display, &major, &minor) != Success ||
      major < 2 || (major == 2 && minor < 2))
    return false;
  unsigned char events[XIMaskLen(XI_RawButtonPress)]{};
  XISetMask(events, XI_RawKeyPress);
  XISetMask(events, XI_RawKeyRelease);
  XISetMask(events, XI_RawButtonPress);
  XIEventMask selection{XIAllMasterDevices, sizeof(events), events};
  if (XISelectEvents(display, DefaultRootWindow(display), &selection, 1) != Success)
    return false;
  XFlush(display);
  altKeys = {XKeysymToKeycode(display, XK_Alt_L), XKeysymToKeycode(display, XK_Alt_R)};
  if (!altKeys[0] && !altKeys[1])
    return false;
  const std::array<KeySym, 11> symbols{XK_Control_L, XK_Control_R, XK_Shift_L, XK_Shift_R,
      XK_Super_L, XK_Super_R, XK_Meta_L, XK_Meta_R, XK_Hyper_L, XK_Hyper_R, XK_ISO_Level3_Shift};
  for (size_t index = 0; index < symbols.size(); ++index)
    modifiers[index] = XKeysymToKeycode(display, symbols[index]);
  notifier = std::make_unique<QSocketNotifier>(ConnectionNumber(display), QSocketNotifier::Read);
  QObject::connect(notifier.get(), &QSocketNotifier::activated, &service, [this] { drain(); });
  return true;
#else
  return false;
#endif
}

QuickWake::Listener::~Listener() {
#if defined(Q_OS_WIN)
  if (registered) {
    qApp->removeNativeEventFilter(this);
    const RAWINPUTDEVICE device{0x01, 0x06, RIDEV_REMOVE, nullptr};
    RegisterRawInputDevices(&device, 1, sizeof(device));
  }
#elif defined(Q_OS_MACOS)
  if (source) {
    CFRunLoopRemoveSource(CFRunLoopGetMain(), source, kCFRunLoopCommonModes);
    CFRelease(source);
  }
  if (tap) {
    CFMachPortInvalidate(tap);
    CFRelease(tap);
  }
#elif defined(Q_OS_LINUX)
  notifier.reset();
  if (display)
    XCloseDisplay(display);
#endif
}

bool QuickWake::Listener::nativeEventFilter(const QByteArray &, void *message, qintptr *) {
#if defined(Q_OS_WIN)
  const auto &event = *static_cast<MSG *>(message);
  if (event.message != WM_INPUT || event.hwnd != reinterpret_cast<HWND>(receiver.winId()))
    return false;
  RAWINPUT input{};
  UINT bytes = sizeof(input);
  const auto read = GetRawInputData(reinterpret_cast<HRAWINPUT>(event.lParam), RID_INPUT,
                                   &input, &bytes, sizeof(RAWINPUTHEADER));
  if (read == UINT(-1) || input.header.dwType != RIM_TYPEKEYBOARD)
    return false;
  const auto &key = input.data.keyboard;
  const bool down = !(key.Flags & RI_KEY_BREAK);
  if (key.VKey == VK_MENU || key.VKey == VK_LMENU || key.VKey == VK_RMENU) {
    const auto pressed = [](int code) { return GetAsyncKeyState(code) < 0; };
    alt(key.VKey == VK_RMENU || (key.Flags & RI_KEY_E0) ? VK_RMENU : VK_LMENU, down, event.time,
        pressed(VK_CONTROL) || pressed(VK_SHIFT) || pressed(VK_LWIN) || pressed(VK_RWIN));
  } else if (down && key.VKey != 0xff) {
    gesture.interrupt();
  }
#else
  Q_UNUSED(message);
#endif
  return false;
}

#if defined(Q_OS_MACOS)
CGEventRef QuickWake::Listener::event(CGEventTapProxy, CGEventType type, CGEventRef value, void *context) {
  auto &self = *static_cast<Listener *>(context);
  if (type == kCGEventTapDisabledByTimeout || type == kCGEventTapDisabledByUserInput) {
    self.gesture = {};
    if (type == kCGEventTapDisabledByTimeout)
      CGEventTapEnable(self.tap, true);
  } else if (type == kCGEventFlagsChanged) {
    const auto key = CGEventGetIntegerValueField(value, kCGKeyboardEventKeycode);
    if (key == 58 || key == 61) {
      const auto flags = CGEventGetFlags(value);
      const auto time = quint32(CGEventGetTimestamp(value) / 1000000);
      self.alt(int(key), flags & (key == 58 ? NX_DEVICELALTKEYMASK : NX_DEVICERALTKEYMASK), time,
               flags & (kCGEventFlagMaskShift | kCGEventFlagMaskControl | kCGEventFlagMaskCommand |
                        kCGEventFlagMaskSecondaryFn));
    } else {
      self.gesture.interrupt();
    }
  } else {
    self.gesture.interrupt();
  }
  return value;
}
#elif defined(Q_OS_LINUX)
void QuickWake::Listener::drain() {
  while (XPending(display)) {
    XEvent event{};
    XNextEvent(display, &event);
    auto &cookie = event.xcookie;
    if (event.type != GenericEvent || cookie.extension != opcode || !XGetEventData(display, &cookie))
      continue;
    const auto &raw = *static_cast<XIRawEvent *>(cookie.data);
    const bool down = cookie.evtype == XI_RawKeyPress;
    if ((down || cookie.evtype == XI_RawKeyRelease) &&
        std::any_of(altKeys.begin(), altKeys.end(), [&](KeyCode key) { return key && key == raw.detail; })) {
      if (!(raw.flags & XIKeyRepeat)) {
        char keys[32]{};
        XQueryKeymap(display, keys);
        const bool modified = std::any_of(modifiers.begin(), modifiers.end(), [&](KeyCode key) {
          return key && key != altKeys[0] && key != altKeys[1] &&
                 (keys[key / 8] & (1 << (key % 8)));
        });
        alt(raw.detail, down, quint32(raw.time), modified);
      }
    } else if (down || cookie.evtype == XI_RawButtonPress) {
      gesture.interrupt();
    }
    XFreeEventData(display, &cookie);
  }
}
#endif

void QuickWake::Listener::activate(QWindow *window, quint32 time) {
#if defined(Q_OS_WIN)
  SetForegroundWindow(reinterpret_cast<HWND>(window->winId()));
  Q_UNUSED(time);
#elif defined(Q_OS_MACOS)
  if (@available(macOS 14.0, *))
    [NSApp activate];
  else
    [NSApp activateIgnoringOtherApps:YES];
  window->requestActivate();
  Q_UNUSED(time);
#elif defined(Q_OS_LINUX)
  // Use the timestamp of the user's Alt release, even when Qt was in the tray.
  XEvent event{};
  event.xclient.type = ClientMessage;
  event.xclient.display = display;
  event.xclient.window = window->winId();
  event.xclient.message_type = XInternAtom(display, "_NET_ACTIVE_WINDOW", False);
  event.xclient.format = 32;
  event.xclient.data.l[0] = 1; // Application, as defined by EWMH.
  event.xclient.data.l[1] = time;
  XSendEvent(display, DefaultRootWindow(display), False,
             SubstructureRedirectMask | SubstructureNotifyMask, &event);
  XFlush(display);
#else
  Q_UNUSED(window);
  Q_UNUSED(time);
#endif
}
