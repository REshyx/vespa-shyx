#ifndef pqSHYXRemeshUncappedHistogramPanel_h
#define pqSHYXRemeshUncappedHistogramPanel_h

#include "pqPropertyWidget.h"

#include <QPointer>
#include <QVector>
#include <memory>

class QCheckBox;
class QLabel;
class QTimer;
class pqPipelineSource;
class vtkEventQtSlotConnect;
class vtkSMPropertyGroup;

/**
 * Read-only ICC target-size histogram for SHYX Remesh With Endpoint and
 * SHYX Adaptive Isotropic Remesher. Client-side preview from Input. With
 * Live refresh checked (default), updates as AdaptiveTolerance and Min/Max
 * edge length change (unchecked values, debounced). Uncheck to keep the last
 * result and use Refresh. Shows sizes after clamp to [Min, Max].
 */
class pqSHYXRemeshUncappedHistogramPanel : public pqPropertyWidget
{
  Q_OBJECT
  typedef pqPropertyWidget Superclass;

public:
  pqSHYXRemeshUncappedHistogramPanel(
    vtkSMProxy* proxy, vtkSMPropertyGroup* smgroup, QWidget* parent = nullptr);
  ~pqSHYXRemeshUncappedHistogramPanel() override;

private Q_SLOTS:
  void schedulePreview();
  void schedulePreviewDebounced();
  void runPreview();
  void onRefreshClicked();
  void onLiveRefreshToggled(bool checked);
  void onPipelineDataUpdated();

private:
  class Canvas;
  struct PreviewState;

  bool liveRefreshEnabled() const;
  void executePreview();
  void setHistogramDisplay(const QVector<double>& counts, double rangeMin, double rangeMax,
    int sampleCount, double uncappedMin, double uncappedMax, bool hasUncappedRange);
  bool computePreviewFromInput();

  QPointer<pqPipelineSource> PipelineSource;
  QCheckBox* LiveRefreshCheck = nullptr;
  QLabel* SummaryLabel = nullptr;
  Canvas* Chart = nullptr;
  vtkEventQtSlotConnect* PropertyConnect = nullptr;
  QTimer* DebounceTimer = nullptr;
  bool PreviewPending = false;
  std::shared_ptr<PreviewState> Preview;
};

#endif
