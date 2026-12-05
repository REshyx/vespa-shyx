#include "pqSHYXRenderFramesViewFrameActions.h"

#include "pqAnimationProgressDialog.h"
#include "pqApplicationCore.h"
#include "pqCoreUtilities.h"
#include "pqProgressManager.h"
#include "pqProxyWidgetDialog.h"
#include "pqRenderView.h"
#include "pqSaveScreenshotReaction.h"
#include "pqServer.h"
#include "pqServerManagerModel.h"
#include "pqView.h"
#include "pqViewFrame.h"

#include "vtkSMParaViewPipelineController.h"
#include "vtkSMPropertyHelper.h"
#include "vtkSMPropertyLink.h"
#include "vtkSMSaveAnimationProxy.h"
#include "vtkSMSession.h"
#include "vtkSMSessionProxyManager.h"
#include "vtkSMViewLayoutProxy.h"
#include "vtkSMViewProxy.h"
#include "vtkSmartPointer.h"
#include "vtkVector.h"
#include "vtkWeakPointer.h"

#include <QAction>
#include <QApplication>
#include <QIcon>
#include <QPointer>
#include <QString>
#include <QTimer>
#include <QToolBar>
#include <QWidget>

namespace
{
constexpr char kActionObjectName[] = "actionSHYXRenderFrames";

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
  // pqViewFrame::addTitleBarAction() names the action after its title; the
  // standard view actions add it as "Change Interaction Mode".
  return action->objectName().contains(QLatin1String("Interaction Mode"), Qt::CaseInsensitive) ||
    action->text().contains(QLatin1String("Interaction Mode"), Qt::CaseInsensitive);
}

/**
 * The interaction-mode button belongs to ParaView's standard view-frame actions
 * and may be appended after ours, so move our action in front of it.
 */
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

/**
 * Same code path as Qt/ApplicationComponents/pqSaveAnimationReaction.cxx:
 * a "SaveAnimation" proxy (image resolution, colouring, format, compression and
 * suffix live in its property panel), the regular options dialog and the
 * standard progress dialog with its Abort button.
 *
 * Using the proxy means the written images come from the same renderer and
 * settings as the view, so framing and colouring match the GUI exactly.
 */
void SaveAnimation(pqView* view)
{
  pqRenderView* renderView = qobject_cast<pqRenderView*>(view);
  if (!renderView)
  {
    return;
  }

  pqServer* server = renderView->getServer();
  if (!server)
  {
    return;
  }

  vtkSMSession* session = server->session();
  vtkSMSessionProxyManager* pxm = server->proxyManager();
  vtkWeakPointer<vtkSMViewProxy> viewProxy = renderView->getViewProxy();
  vtkWeakPointer<vtkSMViewLayoutProxy> layout = vtkSMViewLayoutProxy::FindLayout(viewProxy);

  vtkNew<vtkSMParaViewPipelineController> controller;
  vtkWeakPointer<vtkSMProxy> scene = controller->FindAnimationScene(session);

  vtkSmartPointer<vtkSMProxy> proxy;
  proxy.TakeReference(pxm->NewProxy("misc", "SaveAnimation"));
  vtkSMSaveAnimationProxy* animationProxy = vtkSMSaveAnimationProxy::SafeDownCast(proxy);
  if (!animationProxy)
  {
    qCritical("SaveAnimation proxy is unavailable.");
    return;
  }

  // The file name determines part of the options (format, suffix).
  vtkTypeUInt32 location = 0;
  const QString filename =
    pqSaveScreenshotReaction::promptFileName(animationProxy, QStringLiteral("*.png"), location);
  if (filename.isEmpty())
  {
    return;
  }

  // Keep the layout separator settings out of the exported images.
  const int separatorWidth = vtkSMPropertyHelper(animationProxy, "SeparatorWidth").GetAsInt();
  double separatorColor[3];
  vtkSMPropertyHelper(animationProxy, "SeparatorColor").Get(separatorColor, 3);
  vtkNew<vtkSMPropertyLink> widthLink;
  vtkNew<vtkSMPropertyLink> colorLink;
  if (layout)
  {
    widthLink->AddLinkedProperty(animationProxy, "SeparatorWidth", vtkSMLink::INPUT);
    widthLink->AddLinkedProperty(layout, "SeparatorWidth", vtkSMLink::OUTPUT);
    colorLink->AddLinkedProperty(animationProxy, "SeparatorColor", vtkSMLink::INPUT);
    colorLink->AddLinkedProperty(layout, "SeparatorColor", vtkSMLink::OUTPUT);
  }

  controller->PreInitializeProxy(animationProxy);
  vtkSMPropertyHelper(animationProxy, "View").Set(viewProxy);
  vtkSMPropertyHelper(animationProxy, "Layout").Set(layout);
  vtkSMPropertyHelper(animationProxy, "AnimationScene").Set(scene);
  animationProxy->UpdateDefaultsAndVisibilities(filename.toUtf8().data());
  controller->PostInitializeProxy(animationProxy);

  bool restorePreviewMode = false;
  if (layout)
  {
    int previewMode[2] = { -1, -1 };
    vtkSMPropertyHelper previewHelper(layout, "PreviewMode");
    previewHelper.Get(previewMode, 2);
    if (previewMode[0] == 0 && previewMode[1] == 0)
    {
      // Not in preview mode: enter it at the layout size, like the built-in
      // reaction does, so the exported images use the full view area.
      const vtkVector2i layoutSize = layout->GetSize();
      previewHelper.Set(layoutSize.GetData(), 2);
      restorePreviewMode = true;
    }
    else
    {
      vtkSMPropertyHelper(animationProxy, "SaveAllViews").Set(1);
    }
  }

  pqProxyWidgetDialog dialog(animationProxy, pqCoreUtilities::mainWidget());
  dialog.setObjectName("SaveAnimationDialog");
  dialog.setApplyChangesImmediately(true);
  dialog.setWindowTitle(QObject::tr("Save Animation Options"));
  dialog.setEnableSearchBar(true);
  dialog.setSettingsKey("SaveAnimationDialog");

  if (dialog.exec() == QDialog::Accepted)
  {
    pqAnimationProgressDialog progress(QObject::tr("Save animation progress"),
      QObject::tr("Abort"), 0, 100, pqCoreUtilities::mainWidget());
    progress.setWindowTitle(QObject::tr("Saving Animation ..."));
    progress.setAnimationScene(scene);
    progress.show();

    pqApplicationCore* core = pqApplicationCore::instance();
    pqProgressManager* progressManager = core ? core->getProgressManager() : nullptr;
    bool previous = false;
    if (progressManager)
    {
      // The progress dialog is modal, so the progress manager must not swallow
      // interaction events - otherwise its Abort button never fires.
      previous = progressManager->unblockEvents(true);
    }

    animationProxy->WriteAnimation(filename.toUtf8().data(), location);

    if (progressManager)
    {
      progressManager->unblockEvents(previous);
    }
  }

  if (layout)
  {
    vtkSMPropertyHelper(layout, "SeparatorWidth").Set(separatorWidth);
    vtkSMPropertyHelper(layout, "SeparatorColor").Set(separatorColor, 3);
    if (restorePreviewMode)
    {
      int size[2] = { 0, 0 };
      vtkSMPropertyHelper(layout, "PreviewMode").Set(size, 2);
    }
    layout->UpdateVTKObjects();
    widthLink->RemoveAllLinks();
    colorLink->RemoveAllLinks();
  }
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

  // Avoid duplicate buttons when installOnExistingViews() races with newFrame().
  if (frame->findChild<QAction*>(QLatin1String(kActionObjectName)))
  {
    return;
  }

  QAction* action =
    frame->addTitleBarAction(QIcon(":/VESPA/SHYX_Default.svg"), tr("Save Animation"));
  action->setObjectName(QLatin1String(kActionObjectName));
  action->setToolTip(tr("Save the animation of this view (same options and progress dialog "
                        "as File > Save Animation)"));

  QPointer<pqView> viewGuard(view);
  QObject::connect(action, &QAction::triggered, action, [viewGuard]() {
    SaveAnimation(viewGuard.data());
  });

  // The standard view-frame actions are added by another interface; give them a
  // chance to run, then move our button in front of the interaction-mode one.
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

  // Path 1: walk the parent chain from each view widget (usual case).
  for (auto it = widgetToView.constBegin(); it != widgetToView.constEnd(); ++it)
  {
    if (pqViewFrame* frame = FindViewFrameForWidget(it.key()))
    {
      this->frameConnected(frame, it.value());
    }
  }

  // Path 2: scan every pqViewFrame (covers deferred layout / unusual parenting).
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


