#include "areacapture.h"
#include "clipboard.h"
#include "codecworker.h"
#include "pngtransfer.h"
#include <QApplication>
#include <QCoreApplication>
#include <QDialog>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <memory>
#include <QLabel>
#include <QPushButton>
#include <QTextStream>
#include <QVBoxLayout>
#ifdef Q_OS_WIN
#include <windows.h>
#endif

using namespace deskskim;

static bool processImage(const QString &action, const QString &source, const QString &target, QString &message)
{
  QString error;
  const auto input = action == "--save-image" ? readClipboard(error) : loadFile(source, error);
  const auto image = error.isEmpty() ? decodeImage(input, error) : QImage{};
  const auto png = error.isEmpty() ? encodePng(image, error) : QByteArray{};
  if (error.isEmpty()) {
    if (action == "--copy-image") publishClipboard(png, image, error);
    else writeFile(target, png, error);
  }
  if (!error.isEmpty()) { message = error; return false; }
  message = QStringLiteral("%1 × %2 像素，%3 KiB。").arg(image.width()).arg(image.height()).arg((png.size() + 1023) / 1024);
  return true;
}

static QByteArray captureArea(int timeout, AreaCapture::Result &result)
{
  AreaCapture operation;
  QEventLoop loop;
  QByteArray png;
  result = AreaCapture::Result::Failed;
  if (operation.start(timeout, [&](auto status, auto data) {
        result = status;
        png = std::move(data);
        loop.quit();
      }))
    loop.exec();
  return png;
}

static QString capture()
{
  const auto previous = clipboardRevision();
  AreaCapture::Result result;
  const auto png = captureArea(120000, result);
  if (result == AreaCapture::Result::Cancelled)
    return QStringLiteral("已取消选区。");
  if (result == AreaCapture::Result::Expired)
    return QStringLiteral("选区已超时。");
  QString error;
  const auto image = decodeImage(png, error);
  if (image.isNull())
    return QStringLiteral("无法取得区域截图，请检查截图权限。");
  if (!publishClipboard(png, image, error, previous))
    return error;
  return QStringLiteral("截图已复制。%1 × %2 像素。").arg(image.width()).arg(image.height());
}

#ifdef Q_OS_WIN
class WorkerPipe final : public QIODevice
{
public:
  explicit WorkerPipe(HANDLE handle) : m_handle(handle) {}
  bool failed() const { return m_failed; }
  bool isSequential() const override { return true; }

protected:
  qint64 readData(char *data, qint64 size) override
  {
    DWORD count = 0;
    if (ReadFile(m_handle, data, static_cast<DWORD>(qMin(size, qint64(pngChunkBytes))), &count, nullptr))
      return count;

    const auto code = GetLastError();
    if (code == ERROR_HANDLE_EOF || code == ERROR_BROKEN_PIPE)
      return 0;

    m_failed = true;
    setErrorString(QStringLiteral("Image worker input failed with Windows error %1.").arg(code));
    return -1;
  }

  qint64 writeData(const char *data, qint64 size) override
  {
    DWORD count = 0;
    if (WriteFile(m_handle, data, static_cast<DWORD>(qMin(size, qint64(pngChunkBytes))), &count, nullptr))
      return count;

    m_failed = true;
    setErrorString(QStringLiteral("Image worker output failed with Windows error %1.").arg(GetLastError()));
    return -1;
  }

private:
  HANDLE m_handle;
  bool m_failed = false;
};
#endif

static int runCodec(CodecOutput format)
{
#ifdef Q_OS_WIN
  const auto readHandle = GetStdHandle(STD_INPUT_HANDLE);
  const auto writeHandle = GetStdHandle(STD_OUTPUT_HANDLE);
  if (!readHandle || readHandle == INVALID_HANDLE_VALUE || !writeHandle || writeHandle == INVALID_HANDLE_VALUE)
    return 1;
  WorkerPipe input(readHandle), output(writeHandle);
  input.open(QIODevice::ReadOnly);
  output.open(QIODevice::WriteOnly);
  const auto result = imageCodecWorker(input, output, format);
  return result != 0 || input.failed() || output.failed() ? 1 : 0;
#else
  QFile input, output;
  if (!input.open(stdin, QIODevice::ReadOnly) || !output.open(stdout, QIODevice::WriteOnly))
    return 1;
  return imageCodecWorker(input, output, format) == 0 && output.flush() ? 0 : 1;
#endif
}

static int receivePng(const QStringList &args, bool toClipboard)
{
  if (args.size() != 3)
    return 2;
  std::optional<quint64> expectedRevision;
  if (toClipboard) {
    bool revisionOk = false;
    const auto revision = args[2].toULongLong(&revisionOk);
    if (!revisionOk)
      return 2;
    expectedRevision = revision;
  }

  QString error;
#ifdef Q_OS_WIN
  const auto handle = GetStdHandle(STD_INPUT_HANDLE);
  if (!handle || handle == INVALID_HANDLE_VALUE) {
    QTextStream(stderr) << "Image worker has no standard input handle.\n";
    return 1;
  }
  WorkerPipe input(handle);
  input.open(QIODevice::ReadOnly);
#else
  QFile input;
  if (!input.open(stdin, QIODevice::ReadOnly)) {
    QTextStream(stderr) << input.errorString() << '\n';
    return 1;
  }
#endif
  const auto image = receivePngStream(input, {expectedRevision.value_or(0), 0}, error);
#ifdef Q_OS_WIN
  const bool readFailed = input.failed();
#else
  const bool readFailed = input.error() != QFileDevice::NoError;
#endif
  if (readFailed) {
    QTextStream(stderr) << input.errorString() << '\n';
    return 1;
  }
  if (!image) {
    QTextStream(stderr) << error << '\n';
    return 1;
  }
  const bool written = toClipboard ? publishClipboard(image->bytes, image->pixels, error, expectedRevision)
                                   : writeFile(args[2], image->bytes, error);
  if (!written)
    QTextStream(stderr) << error << '\n';
  return written ? 0 : 1;
}


static int sendPng(const QStringList &args)
{
  if (args.size() != 3 && args.size() != 4)
    return 2;

  bool revisionOk = false;
  const auto revision = args[2].toULongLong(&revisionOk);
  if (!revisionOk || revision == 0)
    return 2;

  QString error;
  const bool native = args.size() == 3;
  const auto before = native ? clipboardRevision() : std::optional<quint64>{};
  if (native && !before) {
    QTextStream(stderr) << "Clipboard revision is unavailable for this backend.\n";
    return 1;
  }
  const auto data = native ? readClipboard(error) : loadFile(args[3], error);
  const auto pixels = error.isEmpty() ? decodeImage(data, error) : QImage{};
  if (native && before != clipboardRevision()) {
    QTextStream(stderr) << "Clipboard changed during image capture.\n";
    return 1;
  }
  if (pixels.isNull()) {
    QTextStream(stderr) << error << '\n';
    return 1;
  }

#ifdef Q_OS_WIN
  const auto handle = GetStdHandle(STD_OUTPUT_HANDLE);
  if (!handle || handle == INVALID_HANDLE_VALUE)
    return 1;
  WorkerPipe output(handle);
  output.open(QIODevice::WriteOnly);
#else
  QFile output;
  if (!output.open(stdout, QIODevice::WriteOnly))
    return 1;
#endif
  if (!sendPngStream(output, pixels, revision, error)) {
    QTextStream(stderr) << error << '\n';
    return 1;
  }
#ifndef Q_OS_WIN
  if (!output.flush())
    return 1;
#endif
  return 0;
}

#ifdef DESKSKIM_DESKTOP_PEER
namespace deskskim::peer { int run(int,char **); }
#endif
int main(int argc, char **argv)
{
  const QString action = argc > 1 ? QString::fromLocal8Bit(argv[1]) : QString();
#ifdef DESKSKIM_DESKTOP_PEER
  if(action=="--desktop-peer") return deskskim::peer::run(argc,argv);
#endif
  if (argc == 2 && (action == "--codec-png" || action == "--codec-rgba" || action == "--codec-dimensions")) {
    QCoreApplication app(argc, argv);
    return runCodec(action == "--codec-dimensions" ? CodecOutput::Dimensions :
                    action == "--codec-png" ? CodecOutput::Png : CodecOutput::Pixels);
  }
  if (action == "--send-png") {
#if defined(Q_OS_WIN)
    if (argc == 3) {
      QApplication app(argc, argv);
      return sendPng(app.arguments());
    }
#endif
    QCoreApplication app(argc, argv);
    return sendPng(app.arguments());
  }
  const bool receiveClipboard = action == "--receive-png-clipboard";
  if (action == "--convert" || action == "--version" || action == "--receive-png" ||
      action == "--clipboard-revision" || receiveClipboard) {
    QCoreApplication app(argc, argv);
    const auto args = app.arguments();
    if (action == "--receive-png" || receiveClipboard)
      return receivePng(args, receiveClipboard);
    if (action == "--clipboard-revision") {
      const auto revision = clipboardRevision();
      if (!revision)
        return 1;
      QTextStream(stdout) << *revision << '\n';
      return 0;
    }
    if (action == "--version") { QTextStream(stdout) << "DeskSkim Clipboard 0.1.0-preview.1\n"; return 0; }
    if (args.size() != 4) return 2;
    QString message;
    const bool ok = processImage(action, args[2], args[3], message);
    QTextStream(ok ? stdout : stderr) << message << '\n';
    return ok ? 0 : 1;
  }
  if (!action.isEmpty()) {
    std::unique_ptr<QCoreApplication> runtime;
#if defined(Q_OS_LINUX)
    if (!qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY"))
      runtime = std::make_unique<QCoreApplication>(argc, argv);

#elif defined(Q_OS_MACOS)
    runtime = std::make_unique<QCoreApplication>(argc, argv);
#endif
    if (!runtime) runtime = std::make_unique<QApplication>(argc, argv);
    const auto args = runtime->arguments();
    if (args.size() != 3 || (action != "--copy-image" && action != "--save-image")) return 2;
#if defined(Q_OS_LINUX)
    if (action == "--copy-image" && qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY")) {
      QTextStream(stderr) << "Use the clipboard window on X11 so the selection owner stays alive.\n";
      return 2;
    }
#endif
    QString message;
    const bool ok = processImage(action, args[2], args[2], message);
    QTextStream(ok ? stdout : stderr) << message << '\n';
    return ok ? 0 : 1;
  }
  QApplication app(argc, argv);
  app.setApplicationName("DeskSkim Clipboard");
  QDialog window;
  window.setWindowTitle(QStringLiteral("DeskSkim · 图片剪贴板"));
  auto *layout = new QVBoxLayout(&window);
  layout->setContentsMargins(24, 20, 24, 20);
  layout->setSpacing(12);
  auto *title = new QLabel(QStringLiteral("图片剪贴板"));
  auto font = title->font(); font.setPointSize(font.pointSize() + 5); font.setBold(true); title->setFont(font);
  layout->addWidget(title);
  auto *status = new QLabel(QStringLiteral("选择图片或截取屏幕区域后，即可在支持图片的应用中粘贴。"));
  status->setWordWrap(true);
  auto add = [&](const QString &label, auto callback) {
    auto *button = new QPushButton(label);
    layout->addWidget(button);
    QObject::connect(button, &QPushButton::clicked, &window, callback);
  };
  add(QStringLiteral("复制图片文件…"), [&] {
    const auto path = QFileDialog::getOpenFileName(&window, QStringLiteral("选择图片"), {}, "Images (*.png *.jpg *.jpeg *.bmp *.tif *.tiff)");
    if (path.isEmpty()) return;
    QString message;
    bool ok = processImage("--copy-image", path, {}, message);
    status->setText(ok ? QStringLiteral("图片已复制。") + message : message);
  });
  add(QStringLiteral("截取区域…"), [&] {
    window.hide(); app.processEvents(); const auto message = capture(); window.show(); status->setText(message);
  });
  add(QStringLiteral("将剪贴板图片存为 PNG…"), [&] {
    const auto path = QFileDialog::getSaveFileName(&window, QStringLiteral("保存剪贴板图片"), "DeskSkim.png", "PNG (*.png)");
    if (path.isEmpty()) return;
    QString message;
    bool ok = processImage("--save-image", {}, path, message);
    status->setText(ok ? QStringLiteral("PNG 已保存。") + message : message);
  });
  layout->addWidget(status);
  window.resize(370, window.sizeHint().height());
  window.show();
  return app.exec();
}
