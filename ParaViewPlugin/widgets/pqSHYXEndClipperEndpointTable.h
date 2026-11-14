#ifndef pqSHYXEndClipperEndpointTable_h
#define pqSHYXEndClipperEndpointTable_h

#include "pqPropertyWidget.h"

class QLabel;
class QPushButton;
class QStandardItem;
class QStandardItemModel;
class QTreeView;
class vtkSMPropertyGroup;

/**
 * Endpoints to Clip: one row per leaf, with a clip checkbox, Tangent Depth (1-10),
 * and Clip Offset. Checkboxes stay on EndpointStatus. Depths are (endpoint id, depth)
 * pairs on EndpointTangentDepths. Offsets are (endpoint id, offset) pairs on
 * EndpointClipOffsets. A row with no stored pair shows TangentDepth or ClipOffset.
 *
 * When InteractiveCutPacked has 6 values per row, those saved planes replace both
 * numbers, and the two numeric columns are disabled.
 *
 * Row selection (not the checkbox) is what the cut-plane widget follows.
 * The last column is a Zoom to Data button: it aims the active render view at
 * that opening from outside, along the cut normal, and puts the rotation center
 * on the plane. Camera distance follows the opening size so the cut fills
 * about 60% of the shorter side of the view.
 * The view object name is SHYXEndClipperEndpointTable.
 * Scan Tangent Depths scans every checked row on its own thread. Each thread
 * clips only that opening, with the plane origin fixed on the leaf, and writes
 * the plateau-start depth back into the row. Apply after the scan to clip.
 */
class pqSHYXEndClipperEndpointTable : public pqPropertyWidget
{
    Q_OBJECT
    typedef pqPropertyWidget Superclass;

public:
    pqSHYXEndClipperEndpointTable(
        vtkSMProxy* proxy, vtkSMPropertyGroup* smgroup, QWidget* parent = nullptr);
    ~pqSHYXEndClipperEndpointTable() override;

    bool event(QEvent* e) override;
    void apply() override;
    void reset() override;

Q_SIGNALS:
    void endpointStatusChanged();

private Q_SLOTS:
    void onItemChanged(QStandardItem* item);
    void onPackedChanged();
    void onScanTangentDepths();

private:
    void rebuild();
    void writeStatus();
    void writeDepths(bool pushChecked);
    void writeOffsets(bool pushChecked);
    void toggleAllChecks();
    void refreshHeader();
    void updateHint();
    void updateNumericColumns();
    void refreshScanButton();
    bool interactiveOverrideActive() const;
    Qt::CheckState columnCheckState() const;
    int fallbackDepth() const;
    double fallbackOffset() const;
    int currentEndpointId() const;
    void alignCameraToRow(const QModelIndex& index);
    bool endpointFrame(int endpointId, double origin[3], double normal[3]) const;
    void placeZoomButton(int row);

    QLabel* Hint = nullptr;
    QPushButton* ScanButton = nullptr;
    QStandardItemModel* Model = nullptr;
    QTreeView* View = nullptr;
    QString EndpointPropName;

    bool Updating = false;
    bool UpdatingFromUI = false;
};

#endif
