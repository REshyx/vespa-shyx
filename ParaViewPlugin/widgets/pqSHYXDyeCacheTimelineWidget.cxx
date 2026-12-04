#include "pqSHYXDyeCacheTimelineWidget.h"

#include "pqAnimationManager.h"
#include "pqApplicationCore.h"
#include "pqAnimationScene.h"
#include "pqPipelineSource.h"
#include "pqServerManagerModel.h"

#include "vtkSMIntVectorProperty.h"
#include "vtkSMDoubleVectorProperty.h"
#include "vtkSMProperty.h"
#include "vtkSMProxy.h"

#include <QColor>
#include <QMetaObject>
#include <QPainter>
#include <QPen>
#include <QRectF>
#include <QTimer>
#include <QVBoxLayout>
#include <QVector>
#include <algorithm>

//------------------------------------------------------------------------------
/// Painting only; no signals, so no Q_OBJECT is needed for this helper.
class pqSHYXDyeCacheTimelineCanvas : public QWidget
{
public:
  explicit pqSHYXDyeCacheTimelineCanvas(QWidget* parent)
    : QWidget(parent)
  {
    this->setMinimumHeight(38);
    this->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  }

  QVector<double> Grid;   // frame times the filter advertises
  QVector<double> Cached; // cached frame times, ascending
  double          Start   = 0.0;
  double          End     = 1.0;
  double          Current = 0.0;

protected:
  void paintEvent(QPaintEvent*) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, false);

    const QRectF frame = QRectF(this->rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    painter.fillRect(frame, QColor(246, 246, 246));
    painter.setPen(QColor(190, 190, 190));
    painter.drawRect(frame);

    const double span = this->End > this->Start ? this->End - this->Start : 1.0;
    auto         xOf  = [&](double time)
    { return frame.left() + frame.width() * (time - this->Start) / span; };

    // One faint tick per frame boundary so the bar reads as a ruler. The grid is
    // the time steps the filter advertises, which need not be uniform.
    painter.setPen(QColor(214, 214, 214));
    for (const double time : this->Grid)
    {
      const double x = xOf(time);
      painter.drawLine(QPointF(x, frame.top() + 1), QPointF(x, frame.bottom() - 1));
    }

    // Cached frames: a green block per entry.
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(76, 175, 96));
    for (const double time : this->Cached)
    {
      const double x = xOf(time);
      painter.drawRect(QRectF(x - 2.0, frame.top() + 1.0, 4.0, frame.height() - 2.0));
    }

    // Playhead.
    const double currentX = xOf(this->Current);
    painter.setPen(QPen(QColor(214, 69, 65), 1.5));
    painter.drawLine(QPointF(currentX, frame.top()), QPointF(currentX, frame.bottom()));

    painter.setPen(QColor(96, 96, 96));
    const QString label = this->Grid.isEmpty()
      ? QStringLiteral("%1 cached").arg(this->Cached.size())
      : QStringLiteral("%1 / %2 frames cached").arg(this->Cached.size()).arg(this->Grid.size());
    painter.drawText(frame.adjusted(5, 3, -5, -3), Qt::AlignLeft | Qt::AlignTop, label);
  }
};

//------------------------------------------------------------------------------
pqSHYXDyeCacheTimelineWidget::pqSHYXDyeCacheTimelineWidget(
  vtkSMProxy* proxy, vtkSMProperty* property, QWidget* parent)
  : Superclass(proxy, parent)
{
  (void)property;
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  this->Canvas = new pqSHYXDyeCacheTimelineCanvas(this);
  layout->addWidget(this->Canvas);

  // A zero-delay single shot coalesces the burst of signals one update produces and
  // runs after the frame that triggered them has been integrated, so the pull sees
  // the cache as it is after this step rather than before it.
  this->RefreshTimer = new QTimer(this);
  this->RefreshTimer->setSingleShot(true);
  this->RefreshTimer->setInterval(0);
  this->connect(this->RefreshTimer, SIGNAL(timeout()), this, SLOT(pull()));

  // The filter re-runs on every animation step, and dataUpdated is the signal that
  // says so. animationTimeChanged alone fires before the frame is integrated.
  pqServerManagerModel* model = pqApplicationCore::instance()->getServerManagerModel();
  pqPipelineSource*     source = model ? model->findItem<pqPipelineSource*>(proxy) : nullptr;
  if (source)
  {
    this->connect(source, SIGNAL(dataUpdated(pqPipelineSource*)), this, SLOT(scheduleRefresh()));
  }

  // Move the playhead immediately, even before the frame has been integrated.
  pqAnimationManager* manager =
    qobject_cast<pqAnimationManager*>(pqApplicationCore::instance()->manager("ANIMATION"));
  pqAnimationScene* scene = manager ? manager->getActiveScene() : nullptr;
  if (scene)
  {
    this->connect(scene, SIGNAL(animationTimeChanged(double)), this, SLOT(scheduleRefresh()));
  }

  this->refresh();
}

//------------------------------------------------------------------------------
pqSHYXDyeCacheTimelineWidget::~pqSHYXDyeCacheTimelineWidget() = default;

//------------------------------------------------------------------------------
void pqSHYXDyeCacheTimelineWidget::scheduleRefresh()
{
  if (!this->RefreshTimer->isActive())
  {
    this->RefreshTimer->start();
  }
}

//------------------------------------------------------------------------------
void pqSHYXDyeCacheTimelineWidget::pull()
{
  if (this->Pulling)
  {
    return;
  }
  vtkSMProxy* proxy = this->proxy();
  if (!proxy)
  {
    return;
  }

  // CachedFrameTimes is information-only, and vtkSMProxy::UpdatePropertyInformation
  // is the only thing that refills it. ParaView does that when the panel is rebuilt
  // (selection change, Apply, Reset) and never on a time step, which is why the
  // timeline read "0 cached" however much the cache actually held.
  this->Pulling = true;
  proxy->UpdatePropertyInformation();
  this->Pulling = false;

  this->refresh();
}

//------------------------------------------------------------------------------
void pqSHYXDyeCacheTimelineWidget::refresh()
{
  if (!this->Canvas)
  {
    return;
  }
  vtkSMProxy* proxy = this->proxy();

  this->Canvas->Cached.clear();
  if (auto* times = vtkSMDoubleVectorProperty::SafeDownCast(proxy->GetProperty("CachedFrameTimes")))
  {
    for (unsigned int i = 0; i < times->GetNumberOfElements(); ++i)
    {
      this->Canvas->Cached.push_back(times->GetElement(i));
    }
  }
  std::sort(this->Canvas->Cached.begin(), this->Canvas->Cached.end());

  // The frame grid is what the filter advertises: FrameCount synthesized steps for a
  // stationary input, the input's own (possibly non-uniform) times otherwise.
  this->Canvas->Grid.clear();
  if (auto* steps = vtkSMDoubleVectorProperty::SafeDownCast(proxy->GetProperty("TimestepValues")))
  {
    for (unsigned int i = 0; i < steps->GetNumberOfElements(); ++i)
    {
      this->Canvas->Grid.push_back(steps->GetElement(i));
    }
  }
  if (this->Canvas->Grid.size() < 2)
  {
    int    frames = 60;
    double step   = 1.0 / 30.0;
    if (auto* count = vtkSMIntVectorProperty::SafeDownCast(proxy->GetProperty("FrameCount")))
    {
      if (count->GetNumberOfElements() > 0)
      {
        frames = count->GetElement(0);
      }
    }
    if (auto* timeStep = vtkSMDoubleVectorProperty::SafeDownCast(proxy->GetProperty("TimeStep")))
    {
      if (timeStep->GetNumberOfElements() > 0 && timeStep->GetElement(0) > 0.0)
      {
        step = timeStep->GetElement(0);
      }
    }
    this->Canvas->Grid.clear();
    for (int i = 0; i < std::max(frames, 2); ++i)
    {
      this->Canvas->Grid.push_back(step * static_cast<double>(i));
    }
  }
  std::sort(this->Canvas->Grid.begin(), this->Canvas->Grid.end());

  double start = this->Canvas->Grid.isEmpty() ? 0.0 : this->Canvas->Grid.front();
  double end = this->Canvas->Grid.isEmpty() ? 1.0 : this->Canvas->Grid.back();
  for (const double time : this->Canvas->Cached)
  {
    start = std::min(start, time);
    end   = std::max(end, time);
  }

  this->Canvas->Start = start;
  this->Canvas->End   = end > start ? end : start + 1.0;
  pqAnimationManager* manager =
    qobject_cast<pqAnimationManager*>(pqApplicationCore::instance()->manager("ANIMATION"));
  pqAnimationScene* scene = manager ? manager->getActiveScene() : nullptr;
  if (scene)
  {
    this->Canvas->Current = scene->getAnimationTime();
  }
  this->Canvas->update();
}
