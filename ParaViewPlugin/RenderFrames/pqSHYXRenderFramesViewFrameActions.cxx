#include "pqSHYXRenderFramesViewFrameActions.h"

#include "pqSHYXStatusNotifier.h"

#include "pqApplicationCore.h"
#include "pqCoreUtilities.h"
#include "pqRenderView.h"
#include "pqServerManagerModel.h"
#include "pqView.h"
#include "pqViewFrame.h"

#include "vtkSMPropertyHelper.h"
#include "vtkSMViewProxy.h"

#include <QAction>
#include <QApplication>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPointer>
#include <QProcess>
#include <QProgressDialog>
#include <QPushButton>
#include <QSize>
#include <QSpinBox>
#include <QTimer>
#include <QToolBar>
#include <QWidget>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace
{
constexpr char kActionObjectName[] = "actionSHYXRenderFrames";
constexpr char kResourceScript[] = ":/VESPA/render_state_frames.py";

struct RenderJobs
{
  QList<QProcess*> Processes;
  QProgressDialog* Progress = nullptr;
  int Done = 0;
};

RenderJobs& Jobs()
{
  static RenderJobs jobs;
  return jobs;
}

pqViewFrame* FindViewFrameForWidget(QWidget* widget)
{
  for (QWidget* p = widget ? widget->parentWidget() : nullptr; p; p = p->parentWidget())
  {
    if (auto* frame = qobject_cast<pqViewFrame*>(p))
    {
      return frame;
    }
  }
  return nullptr;
}

bool WidgetRelated(QWidget* a, QWidget* b)
{
  return a && b && (a == b || a->isAncestorOf(b) || b->isAncestorOf(a));
}

bool IsInteractionModeAction(QAction* action)
{
  if (!action)
  {
    return false;
  }
  return action->objectName().contains(QLatin1String("Interaction Mode"), Qt::CaseInsensitive) ||
    action->text().contains(QLatin1String("Interaction Mode"), Qt::CaseInsensitive);
}

void MoveBeforeInteractionMode(pqViewFrame* frame, QAction* action)
{
  if (!frame || !action)
  {
    return;
  }
  for (QToolBar* toolbar : frame->findChildren<QToolBar*>())
  {
    for (QAction* candidate : toolbar->actions())
    {
      if (candidate != action && IsInteractionModeAction(candidate))
      {
        toolbar->removeAction(action);
        toolbar->insertAction(candidate, action);
        return;
      }
    }
  }
}

QString ExtractBundledScript()
{
  QFile resource{ QLatin1String(kResourceScript) };
  if (!resource.open(QIODevice::ReadOnly))
  {
    return QString();
  }
  const QString path = QDir(QDir::tempPath()).filePath(QLatin1String("shyx_render_state_frames.py"));
  QFile out{ path };
  if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate))
  {
    return QString();
  }
  out.write(resource.readAll());
  out.close();
  return path;
}

void CloseProgress()
{
  if (auto* progress = Jobs().Progress)
  {
    progress->close();
    progress->deleteLater();
    Jobs().Progress = nullptr;
  }
}

void FinishJob()
{
  CloseProgress();
  Jobs().Processes.clear();
  pqSHYXStatusNotifier::info(QObject::tr("Frame rendering finished."));
}

void AbortJob()
{
  const QList<QProcess*> processes = Jobs().Processes;
  for (QProcess* process : processes)
  {
    process->kill();
  }
  Jobs().Processes.clear();
  CloseProgress();
  pqSHYXStatusNotifier::warning(QObject::tr("Frame rendering aborted."));
}

void StartParallelRender(pqView* view)
{
  pqRenderView* renderView = qobject_cast<pqRenderView*>(view);
  if (!renderView)
  {
    return;
  }

  if (!Jobs().Processes.isEmpty())
  {
    const auto answer = QMessageBox::question(pqCoreUtilities::mainWidget(),
      QObject::tr("Render time steps"), QObject::tr("A render batch is still running. Abort it?"),
      QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer == QMessageBox::Yes)
    {
      AbortJob();
    }
    return;
  }

  // Default to the size the user actually sees; the render window size is the
  // fallback (they differ under display scaling).
  QSize viewSize = renderView->getSize();
  if (viewSize.width() <= 0 || viewSize.height() <= 0)
  {
    int proxySize[2] = { 0, 0 };
    vtkSMPropertyHelper(renderView->getViewProxy(), "ViewSize").Get(proxySize, 2);
    viewSize = QSize(proxySize[0], proxySize[1]);
  }
  if (viewSize.width() <= 0 || viewSize.height() <= 0)
  {
    viewSize = QSize(1280, 900);
  }

  QDialog dialog(pqCoreUtilities::mainWidget());
  dialog.setWindowTitle(QObject::tr("Render Time Steps (parallel)"));

  auto* dirEdit = new QLineEdit(QDir(QDir::homePath()).filePath(QStringLiteral("frames")), &dialog);
  auto* browse = new QPushButton(QObject::tr("Browse..."), &dialog);
  auto* dirRow = new QWidget(&dialog);
  auto* dirLayout = new QHBoxLayout(dirRow);
  dirLayout->setContentsMargins(0, 0, 0, 0);
  dirLayout->addWidget(dirEdit);
  dirLayout->addWidget(browse);

  auto* prefixEdit = new QLineEdit(QStringLiteral("frame"), &dialog);
  auto* widthSpin = new QSpinBox(&dialog);
  widthSpin->setRange(0, 16384);
  widthSpin->setValue(viewSize.width());
  widthSpin->setSpecialValueText(QObject::tr("state"));
  auto* heightSpin = new QSpinBox(&dialog);
  heightSpin->setRange(0, 16384);
  heightSpin->setValue(viewSize.height());
  heightSpin->setSpecialValueText(QObject::tr("state"));
  auto* workersSpin = new QSpinBox(&dialog);
  workersSpin->setRange(1, 64);
  workersSpin->setValue(4);
  auto* firstSpin = new QSpinBox(&dialog);
  firstSpin->setRange(0, 1000000);
  auto* lastSpin = new QSpinBox(&dialog);
  lastSpin->setRange(-1, 1000000);
  lastSpin->setValue(-1);
  lastSpin->setSpecialValueText(QObject::tr("last"));

  auto* form = new QFormLayout(&dialog);
  form->addRow(QObject::tr("Output directory"), dirRow);
  form->addRow(QObject::tr("File prefix"), prefixEdit);
  form->addRow(QObject::tr("Width"), widthSpin);
  form->addRow(QObject::tr("Height"), heightSpin);
  form->addRow(QObject::tr("Worker processes"), workersSpin);
  form->addRow(QObject::tr("First frame"), firstSpin);
  form->addRow(QObject::tr("Last frame"), lastSpin);
  form->addRow(QString(), new QLabel(QObject::tr("0 = keep the size saved in the state"), &dialog));

  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
  form->addRow(buttons);
  QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
  QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  QObject::connect(browse, &QPushButton::clicked, &dialog, [&]() {
    const QString dir = QFileDialog::getExistingDirectory(&dialog,
      QObject::tr("Output directory"), dirEdit->text(),
      QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);
    if (!dir.isEmpty())
    {
      dirEdit->setText(dir);
    }
  });

  if (dialog.exec() != QDialog::Accepted)
  {
    return;
  }

  const QString outDir = dirEdit->text().trimmed();
  if (outDir.isEmpty())
  {
    pqSHYXStatusNotifier::error(QObject::tr("No output directory given."));
    return;
  }
  QDir().mkpath(outDir);

  const QString script = ExtractBundledScript();
  if (script.isEmpty())
  {
    pqSHYXStatusNotifier::error(QObject::tr("Cannot unpack the frame renderer script."));
    return;
  }

  const QDir appDir(QCoreApplication::applicationDirPath());
  const QString pvpython = appDir.filePath(QLatin1String("pvpython.exe"));
  if (!QFileInfo::exists(pvpython))
  {
    pqSHYXStatusNotifier::error(QObject::tr("pvpython.exe was not found next to ParaView."));
    return;
  }

  const QString statePath =
    QDir(QDir::tempPath()).filePath(QLatin1String("shyx_render_frames_state.pvsm"));
  pqApplicationCore* core = pqApplicationCore::instance();
  if (!core || !core->saveState(statePath))
  {
    pqSHYXStatusNotifier::error(QObject::tr("Could not save the current state for rendering."));
    return;
  }

  int viewIndex = 0;
  if (core->getServerManagerModel())
  {
    const QList<pqRenderView*> views = core->getServerManagerModel()->findItems<pqRenderView*>();
    const int index = views.indexOf(renderView);
    viewIndex = index < 0 ? 0 : index;
  }

  const int first = firstSpin->value();
  const int last = lastSpin->value();
  const int workers = workersSpin->value();

  QStringList baseArgs;
  baseArgs << script << QLatin1String("--state") << statePath << QLatin1String("--outdir") << outDir
           << QLatin1String("--prefix") << prefixEdit->text() << QLatin1String("--view")
           << QString::number(viewIndex) << QLatin1String("--first") << QString::number(first)
           << QLatin1String("--last") << QString::number(last);
  if (widthSpin->value() > 0 && heightSpin->value() > 0)
  {
    baseArgs << QLatin1String("--width") << QString::number(widthSpin->value())
             << QLatin1String("--height") << QString::number(heightSpin->value());
  }

  const QString indexPlugin =
    appDir.filePath(QLatin1String("paraview-6.0/plugins/pvNVIDIAIndeX/pvNVIDIAIndeX.dll"));
  if (QFileInfo::exists(indexPlugin))
  {
    baseArgs << QLatin1String("--plugin") << indexPlugin;
  }
  const QString extraPlugins = qEnvironmentVariable("SHYX_RENDER_PLUGINS");
  if (!extraPlugins.isEmpty())
  {
    for (const QString& path : extraPlugins.split(QLatin1Char(';'), Qt::SkipEmptyParts))
    {
      baseArgs << QLatin1String("--plugin") << path.trimmed();
    }
  }

  auto* progress = new QProgressDialog(QObject::tr("Rendering time steps..."),
    QObject::tr("Abort"), 0, 0, pqCoreUtilities::mainWidget());
  progress->setWindowTitle(QObject::tr("Rendering Animation ..."));
  progress->setWindowModality(Qt::WindowModal);
  progress->setAutoClose(false);
  progress->setAutoReset(false);
  progress->setMinimumDuration(0);
  progress->setValue(0);
  Jobs().Progress = progress;
  Jobs().Done = 0;
  QObject::connect(progress, &QProgressDialog::canceled, []() { AbortJob(); });
  progress->show();

  for (int i = 0; i < workers; ++i)
  {
    auto* process = new QProcess(qApp);
    QStringList args = baseArgs;
    args << QLatin1String("--parts") << QString::number(workers) << QLatin1String("--part")
         << QString::number(i);

    QObject::connect(process, &QProcess::readyReadStandardOutput, process, [process]() {
      const QString text = QString::fromLocal8Bit(process->readAllStandardOutput());
      const QStringList lines = text.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
      for (const QString& line : lines)
      {
        if (line.startsWith(QLatin1String("frame")))
        {
          ++Jobs().Done;
          if (auto* dialog = Jobs().Progress)
          {
            dialog->setLabelText(QObject::tr("%1 frame(s) written").arg(Jobs().Done));
          }
        }
      }
    });
    QObject::connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), process,
      [process](int, QProcess::ExitStatus) {
        Jobs().Processes.removeAll(process);
        process->deleteLater();
        if (Jobs().Processes.isEmpty() && Jobs().Progress)
        {
          FinishJob();
        }
      });
    QObject::connect(process, &QProcess::errorOccurred, process, [process](QProcess::ProcessError) {
      Jobs().Processes.removeAll(process);
      process->deleteLater();
      if (Jobs().Processes.isEmpty() && Jobs().Progress)
      {
        FinishJob();
      }
    });

    process->setWorkingDirectory(outDir);
    process->setProcessChannelMode(QProcess::SeparateChannels);
    process->setStandardErrorFile(
      QDir(outDir).filePath(QStringLiteral("render_worker_%1.log").arg(i)));
#ifdef Q_OS_WIN
    // pvpython is a console program; without CREATE_NO_WINDOW every worker keeps
    // its own console window open for the whole batch.
    process->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* args) {
      args->flags |= CREATE_NO_WINDOW;
      args->startupInfo->dwFlags |= STARTF_USESHOWWINDOW;
      args->startupInfo->wShowWindow = SW_HIDE;
    });
#endif
    process->start(pvpython, args);
    Jobs().Processes << process;
  }

  pqSHYXStatusNotifier::info(
    QObject::tr("Rendering with %1 processes into %2").arg(workers).arg(QDir::toNativeSeparators(outDir)));
}
} // namespace

//-----------------------------------------------------------------------------
pqSHYXRenderFramesViewFrameActions::pqSHYXRenderFramesViewFrameActions(QObject* parent)
  : Superclass(parent)
{
}

//-----------------------------------------------------------------------------
pqSHYXRenderFramesViewFrameActions::~pqSHYXRenderFramesViewFrameActions() = default;

//-----------------------------------------------------------------------------
void pqSHYXRenderFramesViewFrameActions::frameConnected(pqViewFrame* frame, pqView* view)
{
  if (!frame || !qobject_cast<pqRenderView*>(view))
  {
    return;
  }

  if (frame->findChild<QAction*>(QLatin1String(kActionObjectName)))
  {
    return;
  }

  QAction* action = frame->addTitleBarAction(
    QIcon(":/VESPA/SHYX_Default.svg"), tr("Render Time Steps (parallel)"));
  action->setObjectName(QLatin1String(kActionObjectName));
  action->setToolTip(tr("Render the time series of this view with several headless "
                        "workers; click again to abort"));

  QPointer<pqView> viewGuard(view);
  QObject::connect(action, &QAction::triggered, action, [viewGuard]() {
    StartParallelRender(viewGuard.data());
  });

  QTimer::singleShot(0, frame, [frame, action]() { MoveBeforeInteractionMode(frame, action); });
  QTimer::singleShot(100, frame, [frame, action]() { MoveBeforeInteractionMode(frame, action); });
}

//-----------------------------------------------------------------------------
void pqSHYXRenderFramesViewFrameActions::installOnExistingViews()
{
  pqApplicationCore* core = pqApplicationCore::instance();
  if (!core || !core->getServerManagerModel())
  {
    return;
  }

  const QList<pqRenderView*> views = core->getServerManagerModel()->findItems<pqRenderView*>();
  QHash<QWidget*, pqRenderView*> widgetToView;
  for (pqRenderView* view : views)
  {
    if (view && view->widget())
    {
      widgetToView.insert(view->widget(), view);
    }
  }

  for (auto it = widgetToView.constBegin(); it != widgetToView.constEnd(); ++it)
  {
    if (pqViewFrame* frame = FindViewFrameForWidget(it.key()))
    {
      this->frameConnected(frame, it.value());
    }
  }

  if (!qApp)
  {
    return;
  }
  for (QWidget* w : qApp->allWidgets())
  {
    auto* frame = qobject_cast<pqViewFrame*>(w);
    if (!frame)
    {
      continue;
    }
    QWidget* central = frame->centralWidget();
    if (!central)
    {
      continue;
    }
    for (auto it = widgetToView.constBegin(); it != widgetToView.constEnd(); ++it)
    {
      if (WidgetRelated(central, it.key()))
      {
        this->frameConnected(frame, it.value());
        break;
      }
    }
  }
}
