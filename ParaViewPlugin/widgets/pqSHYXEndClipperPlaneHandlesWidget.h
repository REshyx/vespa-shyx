#ifndef pqSHYXEndClipperPlaneHandlesWidget_h
#define pqSHYXEndClipperPlaneHandlesWidget_h

#include "pqPropertyGroupWidget.h"

#include <QAbstractItemView>
#include <QMetaObject>
#include <QModelIndex>
#include <QPointer>
#include <QShowEvent>
#include <QVector>
#include <vector>

#include "vtkPolyData.h"
#include "vtkSmartPointer.h"

class QCheckBox;
class QLabel;
class pqPipelineSource;
class pqRenderView;
class pqView;
class vtkSMNewWidgetRepresentationProxy;

/**
 * One DisplaySized implicit-plane widget per vessel endpoint (port 1 preview).
 * UseInteractiveCutPlanes is a show/hide toggle only (see vtkSHYXSelectionPlaneClipper).
 * It is not a pipeline change: toggling it must not light Apply.
 * InteractiveCutPacked always drives clipping on the server when it parses.
 * Hiding destroys the plane proxies. They are rebuilt from InteractiveCutPacked
 * the next time the checkbox is turned on. Leaving them attached but disabled
 * crashes the next Apply (endpoint uncheck updates the view while those
 * representations are already removed).
 *
 * Visibility matches the port-1 representation eye icon in the active view (same idea as
 * pqSHYXOBBInteractiveBoxWidget).
 *
 * Endpoint count prefers vertex cells so a wrapper that appends extra points after the
 * 2-per-endpoint clip handles does not inflate the widget count.
 */
class pqSHYXEndClipperPlaneHandlesWidget : public pqPropertyGroupWidget
{
    Q_OBJECT
    typedef pqPropertyGroupWidget Superclass;

public:
    pqSHYXEndClipperPlaneHandlesWidget(
        vtkSMProxy* proxy, vtkSMPropertyGroup* smgroup, QWidget* parent = nullptr);
    ~pqSHYXEndClipperPlaneHandlesWidget() override;

    void select() override;
    void deselect() override;
    void setView(pqView* view) override;

protected:
    void showEvent(QShowEvent* event) override;

private Q_SLOTS:
    void onUseInteractiveToggled(bool on);
    void onUseInteractivePropertyModified();
    void onPipelineDataUpdated();
    void onPlaneInteraction();
    void onPlaneEndInteraction();
    void onEndpointListCurrentChanged(const QModelIndex& current, const QModelIndex& previous);

private:
    void pushUseInteractiveCutPlanes(bool on);
    void syncUseInteractiveCheckboxFromProperty();
    void tearDownPlaneWidgets();
    void rebuildPlaneWidgetsIfNeeded();
    void attachPlaneWidgetsToView();
    void detachPlaneWidgetsFromView();
    void updatePlaneWidgetsVisibility();
    /// Move pick / rotation center to the visible plane origin; camera pose is unchanged.
    void alignPickCenterToVisiblePlane();
    void placePlaneBounds(vtkSMNewWidgetRepresentationProxy* wdg, const double bounds[6]);
    void syncWidgetsFromFilterState();
    void pushPackedFromWidgetsToFilter();
    int  endpointCountFromClipViz(vtkPolyData* viz) const;
    bool readEndpointHandlesFromViz(
        vtkPolyData* viz, int idx, double origin[3], double dirHandle[3]) const;
    void stylePlaneWidget(vtkSMNewWidgetRepresentationProxy* wdg) const;
    void tryConnectEndpointListSelection();
    void disconnectEndpointListSelection();
    void disconnectViewVisibilityLinks();
    /** Copy EndpointInfo → EndpointStatus so File → Save State records checkbox flags. */
    void syncEndpointStatusPropertyFromInfo();
    /** Port 1 clip preview is shown in \a view; true if there is no port-1 display in that view yet. */
    bool isClipPreviewPort1VisibleInView(pqView* view) const;
    static int ParseEndpointIndexFromArrayRowLabel(const QString& label);

    QCheckBox*                  UseInteractiveCheckbox = nullptr;
    QLabel*                     InfoLabel            = nullptr;
    QPointer<pqPipelineSource>  PipelineSource;
    std::vector<vtkSmartPointer<vtkSMNewWidgetRepresentationProxy>> PlaneWidgets;
    std::vector<unsigned long> PlaneEndInteractionTags;
    std::vector<unsigned long> PlaneInteractionTags;
    QVector<QMetaObject::Connection> EndpointListConnections;
    std::vector<QMetaObject::Connection> ViewVisibilityConnections;
    QPointer<QAbstractItemView> EndpointListView;
    int                              ActiveRowEndpointIndex = -1;
    /// Render view that currently hosts HiddenRepresentations for PlaneWidgets (not always == view()).
    QPointer<pqRenderView> LastPlaneHostRenderView;
    bool                             TearingDownPlanes = false;
    bool                             PushingUseInteractive = false;
};

#endif
