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
#include <QFontMetricsF>
#include <QMetaObject>
#include <QPainter>
#include <QPen>
#include <QRectF>
#include <QString>
#include <QTimer>
#include <QVBoxLayout>
#include <QVector>
#include <algorithm>

namespace
{
// Enough resolution to watch a small cache fill up without a wall of decimals:
// 1229 -> "1229", 4.35 -> "4.4", 0.012 -> "0.01", 0.004 -> "<0.01". A round zero would
// claim the cache is empty while the bar still shows frames in it.
QString formatMegabytes(double megabytes)
{
  if (megabytes > 0.0 && megabytes < 0.01)
  {
    return QStringLiteral("<0.01");
  }
  if (megabytes >= 100.0)
  {
    return QString::number(megabytes, 'f', 0);
  }
  return QString::number(megabytes, 'f', megabytes >= 1.0 ? 1 : 2);
}
}

//------------------------------------------------------------------------------
/// Painting only; no signals, so no Q_OBJECT is needed for this helper.
class pqSHYXDyeCacheTimelineCanvas : public QWidget
{
public:
  explicit pqSHYXDyeCacheTimelineCanvas(QWidget* parent)
    : QWidget(parent)
  {
    // One text row above the bar: a full cache paints a green block at every frame, and
    // the labels have to stay readable over that as well as over an empty bar.
    this->setMinimumHeight(54);
    this->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  }

  QVector<double> Grid;   // frame times the filter advertises
  QVector<double> Cached; // cached frame times, ascending
  double          Start   = 0.0;
  double          End     = 1.0;
  double          Current = 0.0;
  // Footprint of the resident frames and the budget it is measured against, both in
  // MB. Budget 0 means the cache is disabled, which reads differently from a cache
  // that is simply still empty.
  double UsedMB   = 0.0;
  double BudgetMB = 0.0;

protected:
  void paintEvent(QPaintEvent*) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, false);

    const QRectF outer = QRectF(this->rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    // The label row follows the widget font rather than a fixed size: the panel font
    // and the display scale both change, and a hard-coded 15 px clips the labels on a
    // large font even though the bar would still fit.
    const double textRow = QFontMetricsF(this->font()).height() + 1.0;
    const QRectF frame(
      outer.left(), outer.top() + textRow, outer.width(), outer.height() - textRow);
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
    const QRectF textRect(outer.left() + 5.0, outer.top() + 1.0, outer.width() - 10.0, textRow - 2.0);
    const QString label = this->Grid.isEmpty()
      ? QStringLiteral("%1 cached").arg(this->Cached.size())
      : QStringLiteral("%1 / %2 frames cached").arg(this->Cached.size()).arg(this->Grid.size());
    painter.drawText(textRect, Qt::AlignLeft | Qt::AlignTop, label);

    // What those frames cost, in the same unit as the Frame Cache (MB) budget row
    // directly above: the left label answers "which frames", this one "how much of
    // the budget". Right-aligned so a narrow panel clips neither side first.
    const QString usage = this->BudgetMB > 0.0
      ? QStringLiteral("%1 / %2 MB").arg(
          formatMegabytes(this->UsedMB), formatMegabytes(this->BudgetMB))
      : QStringLiteral("cache off");
    painter.drawText(textRect, Qt::AlignRight | Qt::AlignTop, usage);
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

  // What the resident frames cost, and the budget the Frame Cache (MB) row holds.
  // CachedFrameMB is pulled with the times above (both are information-only, and
  // UpdatePropertyInformation refills every such property in one round trip), so the
  // two numbers on the bar always come from the same pull.
  this->Canvas->UsedMB = 0.0;
  if (auto* used = vtkSMDoubleVectorProperty::SafeDownCast(proxy->GetProperty("CachedFrameMB")))
  {
    if (used->GetNumberOfElements() > 0)
    {
      this->Canvas->UsedMB = std::max(0.0, used->GetElement(0));
    }
  }
  this->Canvas->BudgetMB = 0.0;
  if (auto* budget = vtkSMDoubleVectorProperty::SafeDownCast(proxy->GetProperty("CacheBudgetMB")))
  {
    if (budget->GetNumberOfElements() > 0)
    {
      this->Canvas->BudgetMB = std::max(0.0, budget->GetElement(0));
    }
  }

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
