#ifndef pqSHYXRenderFramesAutoStart_h
#define pqSHYXRenderFramesAutoStart_h

#include <QObject>
#include <QPointer>

class pqSHYXRenderFramesViewFrameActions;

/**
 * Registers pqSHYXRenderFramesViewFrameActions with the ParaView interface
 * tracker so every RenderView title bar gets the parallel-render button.
 */
class pqSHYXRenderFramesAutoStart : public QObject
{
  Q_OBJECT
  typedef QObject Superclass;

public:
  explicit pqSHYXRenderFramesAutoStart(QObject* parent = nullptr);
  ~pqSHYXRenderFramesAutoStart() override;

  void onStartup();
  void onShutdown();

private:
  Q_DISABLE_COPY(pqSHYXRenderFramesAutoStart)

  QPointer<pqSHYXRenderFramesViewFrameActions> Interface;
};

#endif
