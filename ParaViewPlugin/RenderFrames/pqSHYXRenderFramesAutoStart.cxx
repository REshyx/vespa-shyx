#include "pqSHYXRenderFramesAutoStart.h"

#include "pqSHYXRenderFramesViewFrameActions.h"

#include "pqApplicationCore.h"
#include "pqInterfaceTracker.h"
#include "pqServerManagerModel.h"
#include "pqView.h"

#include <QTimer>

//-----------------------------------------------------------------------------
pqSHYXRenderFramesAutoStart::pqSHYXRenderFramesAutoStart(QObject* parent)
  : Superclass(parent)
{
}

//-----------------------------------------------------------------------------
pqSHYXRenderFramesAutoStart::~pqSHYXRenderFramesAutoStart()
{
  this->onShutdown();
}

//-----------------------------------------------------------------------------
void pqSHYXRenderFramesAutoStart::onStartup()
{
  if (this->Interface)
  {
    return;
  }

  pqApplicationCore* core = pqApplicationCore::instance();
  if (!core || !core->interfaceTracker())
  {
    return;
  }

  this->Interface = new pqSHYXRenderFramesViewFrameActions(core->interfaceTracker());
  core->interfaceTracker()->addInterface(this->Interface);

  // Default RenderView frames are often created before plugins finish loading,
  // and frameConnected() only runs for new frames - patch existing ones.
  this->Interface->installOnExistingViews();
  QTimer::singleShot(0, this, [this]() {
    if (this->Interface)
    {
      this->Interface->installOnExistingViews();
    }
  });
  QTimer::singleShot(100, this, [this]() {
    if (this->Interface)
    {
      this->Interface->installOnExistingViews();
    }
  });

  if (pqServerManagerModel* sm = core->getServerManagerModel())
  {
    QObject::connect(sm, &pqServerManagerModel::viewAdded, this, [this](pqView*) {
      QTimer::singleShot(0, this, [this]() {
        if (this->Interface)
        {
          this->Interface->installOnExistingViews();
        }
      });
    });
  }
}

//-----------------------------------------------------------------------------
void pqSHYXRenderFramesAutoStart::onShutdown()
{
  if (!this->Interface)
  {
    return;
  }

  pqApplicationCore* core = pqApplicationCore::instance();
  if (core && core->interfaceTracker())
  {
    core->interfaceTracker()->removeInterface(this->Interface);
  }
  delete this->Interface;
  this->Interface = nullptr;
}
