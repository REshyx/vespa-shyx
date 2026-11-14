#include "pqSHYXEndClipperEndpointTable.h"

#include "pqActiveObjects.h"
#include "pqArrayListDomain.h"
#include "pqCoreUtilities.h"
#include "pqRenderView.h"
#include "pqSHYXStatusNotifier.h"

#include "vtkCommand.h"
#include "vtkSMArraySelectionDomain.h"
#include "vtkSMDomain.h"
#include "vtkSMDomainIterator.h"
#include "vtkSMDoubleVectorProperty.h"
#include "vtkSMIntVectorProperty.h"
#include "vtkSMProperty.h"
#include "vtkSMPropertyGroup.h"
#include "vtkSMPropertyHelper.h"
#include "vtkSMProxy.h"
#include "vtkSMSourceProxy.h"
#include "vtkSMStringVectorProperty.h"

#include "vtkAlgorithm.h"
#include "vtkCellData.h"
#include "vtkDataArray.h"
#include "vtkIntArray.h"
#include "vtkMath.h"
#include "vtkPVDataInformation.h"
#include "vtkPointData.h"
#include "vtkPolyData.h"

#include <vtkSmartPointer.h>

#include <QAbstractItemView>
#include <QApplication>
#include <QBrush>
#include <QColor>
#include <QDoubleSpinBox>
#include <QDynamicPropertyChangeEvent>
#include <QEvent>
#include <QEventLoop>
#include <QHeaderView>
#include <QIcon>
#include <QLabel>
#include <QList>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QRegularExpression>
#include <QScopedValueRollback>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStandardItem>
#include <QStandardItemModel>
#include <QStyledItemDelegate>
#include <QStyle>
#include <QStyleOptionHeader>
#include <QStyleOptionViewItem>
#include <QTimer>
#include <QToolButton>
#include <QTreeView>
#include <QVBoxLayout>
#include <QWidget>

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <sstream>
#include <vector>

namespace
{
constexpr int kColName   = 0;
constexpr int kColDepth  = 1;
constexpr int kColOffset = 2;
constexpr int kColZoom   = 3;
constexpr int kRoleEndpointId = Qt::UserRole + 1;

int clampDepth(int depth)
{
    if (depth < 1)
    {
        return 1;
    }
    if (depth > 10)
    {
        return 10;
    }
    return depth;
}

int endpointIdFromLabel(const QString& label)
{
    static const QRegularExpression re(QStringLiteral("^Endpoint\\s+(\\d+)"));
    const QRegularExpressionMatch m = re.match(label);
    if (!m.hasMatch())
    {
        return -1;
    }
    bool ok = false;
    const int id = m.captured(1).toInt(&ok);
    return ok && id > 0 ? id : -1;
}

vtkSMArraySelectionDomain* findArraySelectionDomain(vtkSMProperty* prop)
{
    if (!prop)
    {
        return nullptr;
    }
    vtkSmartPointer<vtkSMDomainIterator> iter;
    iter.TakeReference(prop->NewDomainIterator());
    for (iter->Begin(); !iter->IsAtEnd(); iter->Next())
    {
        if (auto* d = vtkSMArraySelectionDomain::SafeDownCast(iter->GetDomain()))
        {
            return d;
        }
    }
    return nullptr;
}

QString formatOffset(double value)
{
    return QString::number(value, 'g', 8);
}

double inPlaneRadius(const double point[3], const double origin[3], const double normal[3])
{
    double offset[3] = { point[0] - origin[0], point[1] - origin[1], point[2] - origin[2] };
    const double along = vtkMath::Dot(offset, normal);
    offset[0] -= along * normal[0];
    offset[1] -= along * normal[1];
    offset[2] -= along * normal[2];
    return std::sqrt(vtkMath::Dot(offset, offset));
}

// Keep the ring nearest the plane origin. A later ring is another branch this
// infinite plane happens to meet, and it starts at least one radius farther out.
double nearestRingRadius(std::vector<double> radii)
{
    if (radii.empty())
    {
        return 0.0;
    }
    std::sort(radii.begin(), radii.end());
    std::size_t split = radii.size();
    double bestGap = 0.0;
    for (std::size_t i = 1; i < radii.size(); ++i)
    {
        const double gap = radii[i] - radii[i - 1];
        if (gap > bestGap)
        {
            bestGap = gap;
            split = i;
        }
    }
    if (split < radii.size() && radii[split - 1] > 1e-9 && bestGap > radii[split - 1])
    {
        return radii[split - 1];
    }
    return radii.back();
}

double capOpeningRadius(
    vtkPolyData* mesh, int endpointId, const double origin[3], const double normal[3])
{
    if (!mesh || endpointId < 1)
    {
        return 0.0;
    }
    auto* ids = vtkIntArray::SafeDownCast(mesh->GetCellData()->GetArray("EndpointIndex"));
    if (!ids || ids->GetNumberOfTuples() < mesh->GetNumberOfCells())
    {
        return 0.0;
    }
    double maxRadius = 0.0;
    bool any = false;
    vtkIdType npts = 0;
    const vtkIdType* pts = nullptr;
    for (vtkIdType cellId = 0; cellId < mesh->GetNumberOfCells(); ++cellId)
    {
        if (ids->GetValue(cellId) != endpointId)
        {
            continue;
        }
        mesh->GetCellPoints(cellId, npts, pts);
        for (vtkIdType i = 0; i < npts; ++i)
        {
            double point[3];
            mesh->GetPoint(pts[i], point);
            maxRadius = std::max(maxRadius, inPlaneRadius(point, origin, normal));
            any = true;
        }
    }
    return any ? maxRadius : 0.0;
}

double planeSectionRadius(vtkPolyData* mesh, const double origin[3], const double normal[3])
{
    if (!mesh || mesh->GetNumberOfPoints() < 2)
    {
        return 0.0;
    }
    double bounds[6];
    mesh->GetBounds(bounds);
    const double sx = bounds[1] - bounds[0];
    const double sy = bounds[3] - bounds[2];
    const double sz = bounds[5] - bounds[4];
    const double diagonal = std::sqrt(sx * sx + sy * sy + sz * sz);
    const double onPlane = std::max(diagonal * 1e-5, 1e-9);

    std::vector<double> radii;
    vtkIdType npts = 0;
    const vtkIdType* pts = nullptr;
    for (vtkIdType cellId = 0; cellId < mesh->GetNumberOfCells(); ++cellId)
    {
        mesh->GetCellPoints(cellId, npts, pts);
        if (npts < 2 || !pts)
        {
            continue;
        }
        std::vector<double> side(static_cast<std::size_t>(npts));
        for (vtkIdType i = 0; i < npts; ++i)
        {
            double point[3];
            mesh->GetPoint(pts[i], point);
            side[static_cast<std::size_t>(i)] = (point[0] - origin[0]) * normal[0] +
                (point[1] - origin[1]) * normal[1] + (point[2] - origin[2]) * normal[2];
        }
        const vtkIdType nEdges = npts >= 3 ? npts : npts - 1;
        for (vtkIdType edge = 0; edge < nEdges; ++edge)
        {
            const vtkIdType i0 = edge;
            const vtkIdType i1 = (edge + 1) % npts;
            const double d0 = side[static_cast<std::size_t>(i0)];
            const double d1 = side[static_cast<std::size_t>(i1)];
            const bool on0 = std::fabs(d0) <= onPlane;
            const bool on1 = std::fabs(d1) <= onPlane;
            if (!on0 && !on1 && d0 * d1 >= 0.0)
            {
                continue;
            }
            double p0[3];
            double p1[3];
            mesh->GetPoint(pts[i0], p0);
            mesh->GetPoint(pts[i1], p1);
            if (on0 && on1)
            {
                radii.push_back(inPlaneRadius(p0, origin, normal));
                radii.push_back(inPlaneRadius(p1, origin, normal));
                continue;
            }
            const double t = on0 ? 0.0 : (on1 ? 1.0 : d0 / (d0 - d1));
            const double hit[3] = { p0[0] + t * (p1[0] - p0[0]), p0[1] + t * (p1[1] - p0[1]),
                p0[2] + t * (p1[2] - p0[2]) };
            radii.push_back(inPlaneRadius(hit, origin, normal));
        }
    }
    return nearestRingRadius(std::move(radii));
}

double centerlineRadiusAt(vtkPolyData* centerline, const double origin[3])
{
    if (!centerline || centerline->GetNumberOfPoints() < 1)
    {
        return 0.0;
    }
    vtkDataArray* radius = nullptr;
    const char* names[] = { "MaximumInscribedSphereRadius", "Radius", "radius" };
    for (const char* name : names)
    {
        vtkDataArray* candidate = centerline->GetPointData()->GetArray(name);
        if (candidate && candidate->GetNumberOfTuples() == centerline->GetNumberOfPoints())
        {
            radius = candidate;
            break;
        }
    }
    if (!radius)
    {
        return 0.0;
    }
    double bestDistance = vtkMath::Inf();
    vtkIdType best = -1;
    for (vtkIdType i = 0; i < centerline->GetNumberOfPoints(); ++i)
    {
        double point[3];
        centerline->GetPoint(i, point);
        const double distance = vtkMath::Distance2BetweenPoints(point, origin);
        if (distance < bestDistance)
        {
            bestDistance = distance;
            best = i;
        }
    }
    if (best < 0)
    {
        return 0.0;
    }
    const double value = radius->GetComponent(best, 0);
    return std::isfinite(value) && value > 0.0 ? value : 0.0;
}

double openingRadius(vtkSMSourceProxy* source, int endpointId, const double origin[3], const double normal[3])
{
    vtkAlgorithm* algorithm = source ? vtkAlgorithm::SafeDownCast(source->GetClientSideObject()) : nullptr;
    if (!algorithm)
    {
        return 0.0;
    }
    auto* outputMesh = vtkPolyData::SafeDownCast(algorithm->GetOutputDataObject(0));
    auto* inputMesh = vtkPolyData::SafeDownCast(algorithm->GetInputDataObject(0, 0));
    double radius = capOpeningRadius(outputMesh, endpointId, origin, normal);
    if (!(radius > 0.0))
    {
        radius = planeSectionRadius(outputMesh, origin, normal);
    }
    if (!(radius > 0.0) && inputMesh != outputMesh)
    {
        radius = planeSectionRadius(inputMesh, origin, normal);
    }
    if (!(radius > 0.0))
    {
        auto* centerline = vtkPolyData::SafeDownCast(algorithm->GetInputDataObject(1, 0));
        radius = centerlineRadiusAt(centerline, origin);
    }
    return radius;
}

int countPackedDoubles(const QString& text)
{
    std::istringstream in(text.toStdString());
    int n = 0;
    double value = 0.0;
    while (in >> value)
    {
        ++n;
    }
    return n;
}

bool parsePackedDoubles(const QString& text, std::vector<double>& out)
{
    out.clear();
    std::istringstream in(text.toStdString());
    double value = 0.0;
    while (in >> value)
    {
        out.push_back(value);
    }
    return !out.empty();
}

class DepthDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QWidget* createEditor(
        QWidget* parent, const QStyleOptionViewItem&, const QModelIndex&) const override
    {
        auto* spin = new QSpinBox(parent);
        spin->setRange(1, 10);
        spin->setFrame(false);
        spin->setAlignment(Qt::AlignCenter);
        return spin;
    }

    void setEditorData(QWidget* editor, const QModelIndex& index) const override
    {
        auto* spin = qobject_cast<QSpinBox*>(editor);
        if (!spin)
        {
            return;
        }
        spin->setValue(clampDepth(index.data(Qt::EditRole).toInt()));
    }

    void setModelData(QWidget* editor, QAbstractItemModel* model, const QModelIndex& index) const override
    {
        auto* spin = qobject_cast<QSpinBox*>(editor);
        if (!spin || !model)
        {
            return;
        }
        const int depth = spin->value();
        model->setData(index, depth, Qt::EditRole);
        model->setData(index, QString::number(depth), Qt::DisplayRole);
    }
};

class OffsetDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QWidget* createEditor(
        QWidget* parent, const QStyleOptionViewItem&, const QModelIndex&) const override
    {
        auto* spin = new QDoubleSpinBox(parent);
        spin->setRange(-1.0e6, 1.0e6);
        spin->setDecimals(4);
        spin->setSingleStep(0.1);
        spin->setFrame(false);
        spin->setAlignment(Qt::AlignCenter);
        return spin;
    }

    void setEditorData(QWidget* editor, const QModelIndex& index) const override
    {
        auto* spin = qobject_cast<QDoubleSpinBox*>(editor);
        if (!spin)
        {
            return;
        }
        spin->setValue(index.data(Qt::EditRole).toDouble());
    }

    void setModelData(QWidget* editor, QAbstractItemModel* model, const QModelIndex& index) const override
    {
        auto* spin = qobject_cast<QDoubleSpinBox*>(editor);
        if (!spin || !model)
        {
            return;
        }
        const double offset = spin->value();
        model->setData(index, offset, Qt::EditRole);
        model->setData(index, formatOffset(offset), Qt::DisplayRole);
    }
};

class EndpointTableHeader : public QHeaderView
{
public:
    std::function<Qt::CheckState()> GetState;
    std::function<void()> ToggleAll;

    explicit EndpointTableHeader(QWidget* parentObject)
        : QHeaderView(Qt::Horizontal, parentObject)
    {
        this->setHighlightSections(false);
        this->setSectionsClickable(false);
        this->setSectionsMovable(false);
    }

protected:
    QSize sectionSizeFromContents(int logicalIndex) const override
    {
        QSize sz = QHeaderView::sectionSizeFromContents(logicalIndex);
        if (logicalIndex != kColName)
        {
            return sz;
        }
        QStyleOptionViewItem option;
        option.initFrom(this);
        option.features = QStyleOptionViewItem::HasCheckIndicator | QStyleOptionViewItem::HasDisplay;
        const QRect checkRect =
            this->style()->subElementRect(QStyle::SE_ItemViewItemCheckIndicator, &option, this);
        sz.rwidth() += checkRect.width();
        sz.setHeight(qMax(sz.height(), checkRect.height() + 4));
        return sz;
    }

    void paintSection(QPainter* painter, const QRect& rect, int logicalIndex) const override
    {
        if (!rect.isValid())
        {
            return;
        }
        if (logicalIndex != kColName || !this->GetState)
        {
            this->CheckRect = QRect();
            this->QHeaderView::paintSection(painter, rect, logicalIndex);
            return;
        }

        QStyleOptionHeader hoption;
        this->initStyleOption(&hoption);
        hoption.section = logicalIndex;
        hoption.rect = rect;
        this->style()->drawControl(QStyle::CE_HeaderSection, &hoption, painter, this);

        QStyleOptionViewItem coption;
        coption.initFrom(this);
        coption.features = QStyleOptionViewItem::HasCheckIndicator | QStyleOptionViewItem::HasDisplay;
        QRect checkRect =
            this->style()->subElementRect(QStyle::SE_ItemViewItemCheckIndicator, &coption, this);
        checkRect.moveLeft(rect.x() + checkRect.x());
        checkRect.moveTop(rect.y() + (rect.height() - checkRect.height()) / 2);
        coption.rect = checkRect;
        coption.state = coption.state & ~QStyle::State_HasFocus;
        switch (this->GetState())
        {
            case Qt::Checked:
                coption.state |= QStyle::State_On;
                break;
            case Qt::PartiallyChecked:
                coption.state |= QStyle::State_NoChange;
                break;
            case Qt::Unchecked:
            default:
                coption.state |= QStyle::State_Off;
                break;
        }
        this->style()->drawPrimitive(QStyle::PE_IndicatorItemViewItemCheck, &coption, painter, this);
        this->CheckRect = checkRect;

        QRect labelRect = rect;
        labelRect.setLeft(checkRect.right() + 4);
        this->QHeaderView::paintSection(painter, labelRect, logicalIndex);
    }

    void mousePressEvent(QMouseEvent* evt) override
    {
        this->PressPosition = evt->pos();
        if (!this->CheckRect.contains(evt->pos()))
        {
            this->QHeaderView::mousePressEvent(evt);
        }
    }

    void mouseReleaseEvent(QMouseEvent* evt) override
    {
        const bool wasClick = (evt->pos() - this->PressPosition).manhattanLength() < 3;
        const bool onCheck = this->CheckRect.contains(this->PressPosition);
        this->PressPosition = QPoint();
        if (evt->button() == Qt::LeftButton && wasClick && onCheck && this->ToggleAll)
        {
            this->ToggleAll();
            return;
        }
        this->QHeaderView::mouseReleaseEvent(evt);
    }

private:
    QPoint PressPosition;
    mutable QRect CheckRect;
};

int depthOfItem(const QStandardItem* item, int fallback)
{
    if (!item)
    {
        return fallback;
    }
    bool ok = false;
    int depth = item->data(Qt::EditRole).toInt(&ok);
    if (!ok)
    {
        depth = item->text().toInt(&ok);
    }
    return ok ? clampDepth(depth) : fallback;
}

double offsetOfItem(const QStandardItem* item, double fallback)
{
    if (!item)
    {
        return fallback;
    }
    bool ok = false;
    const double offset = item->data(Qt::EditRole).toDouble(&ok);
    if (ok && std::isfinite(offset))
    {
        return offset;
    }
    const double parsed = item->text().toDouble(&ok);
    return ok && std::isfinite(parsed) ? parsed : fallback;
}
}

pqSHYXEndClipperEndpointTable::pqSHYXEndClipperEndpointTable(
    vtkSMProxy* smproxy, vtkSMPropertyGroup* smgroup, QWidget* parentObject)
    : Superclass(smproxy, parentObject)
{
    Q_UNUSED(smgroup);

    auto* vbox = new QVBoxLayout(this);
    vbox->setContentsMargins(0, 0, 0, 0);
    vbox->setSpacing(2);

    this->Hint = new QLabel(this);
    this->Hint->setWordWrap(true);
    this->Hint->setStyleSheet(QStringLiteral("color: gray; font-size: 11px;"));
    vbox->addWidget(this->Hint);

    this->Model = new QStandardItemModel(0, 4, this);
    this->Model->setHorizontalHeaderLabels(
        { tr("Endpoint"), tr("Tangent Depth"), tr("Clip Offset"), QString() });
    this->Model->setHeaderData(kColName, Qt::Horizontal,
        tr("Check endpoints to clip. The header checkbox selects or clears every row."),
        Qt::ToolTipRole);
    this->Model->setHeaderData(kColDepth, Qt::Horizontal,
        tr("Skeleton edges walked inward from this endpoint to estimate the cut normal. "
           "1 follows the leaf; larger values average a longer segment. Range 1-10."),
        Qt::ToolTipRole);
    this->Model->setHeaderData(kColOffset, Qt::Horizontal,
        tr("Shift this endpoint's plane along its tangent. Positive moves outward, "
           "negative moves inward."),
        Qt::ToolTipRole);
    this->Model->setHeaderData(kColZoom, Qt::Horizontal,
        tr("Aim the camera at this opening, same icon as Zoom to Data."),
        Qt::ToolTipRole);

    this->View = new QTreeView(this);
    this->View->setObjectName(QStringLiteral("SHYXEndClipperEndpointTable"));
    this->View->setModel(this->Model);
    this->View->setItemDelegateForColumn(kColDepth, new DepthDelegate(this->View));
    this->View->setItemDelegateForColumn(kColOffset, new OffsetDelegate(this->View));
    this->View->setRootIsDecorated(false);
    this->View->setIndentation(0);
    this->View->setAllColumnsShowFocus(true);
    this->View->setUniformRowHeights(true);
    this->View->setSelectionBehavior(QAbstractItemView::SelectRows);
    this->View->setSelectionMode(QAbstractItemView::SingleSelection);
    this->View->setEditTriggers(QAbstractItemView::SelectedClicked |
        QAbstractItemView::EditKeyPressed | QAbstractItemView::AnyKeyPressed);
    this->View->setMinimumHeight(140);

    auto* header = new EndpointTableHeader(this->View);
    header->GetState = [this]() { return this->columnCheckState(); };
    header->ToggleAll = [this]() { this->toggleAllChecks(); };
    header->setStretchLastSection(false);
    this->View->setHeader(header);
    header->setSectionResizeMode(kColName, QHeaderView::Stretch);
    header->setSectionResizeMode(kColDepth, QHeaderView::ResizeToContents);
    header->setSectionResizeMode(kColOffset, QHeaderView::ResizeToContents);
    header->setSectionResizeMode(kColZoom, QHeaderView::Fixed);
    header->resizeSection(kColZoom, 28);
    vbox->addWidget(this->View, 1);

    this->ScanButton = new QPushButton(tr("Scan Tangent Depths"), this);
    vbox->addWidget(this->ScanButton);
    QObject::connect(this->ScanButton, &QPushButton::clicked, this,
        &pqSHYXEndClipperEndpointTable::onScanTangentDepths);

    QObject::connect(this->Model, &QStandardItemModel::itemChanged, this,
        &pqSHYXEndClipperEndpointTable::onItemChanged);
    QObject::connect(this->View, &QAbstractItemView::clicked, this, [this](const QModelIndex& index) {
        if ((index.column() == kColDepth || index.column() == kColOffset) &&
            (index.flags() & Qt::ItemIsEditable))
        {
            this->View->edit(index);
        }
    });

    this->EndpointPropName = QStringLiteral("EndpointStatus");
    vtkSMProperty* statusProp = smproxy ? smproxy->GetProperty("EndpointStatus") : nullptr;
    if (statusProp)
    {
        if (auto* dom = findArraySelectionDomain(statusProp))
        {
            new pqArrayListDomain(this, this->EndpointPropName, smproxy, statusProp, dom);
        }
        this->addPropertyLink(this, this->EndpointPropName.toUtf8().data(),
            SIGNAL(endpointStatusChanged()), statusProp);
    }

    if (smproxy)
    {
        if (vtkSMProperty* packed = smproxy->GetProperty("InteractiveCutPacked"))
        {
            pqCoreUtilities::connect(
                packed, vtkCommand::ModifiedEvent, this, SLOT(onPackedChanged()));
        }
    }

    this->updateHint();
    this->refreshScanButton();
}

pqSHYXEndClipperEndpointTable::~pqSHYXEndClipperEndpointTable() = default;

bool pqSHYXEndClipperEndpointTable::event(QEvent* e)
{
    if (e->type() == QEvent::DynamicPropertyChange && !this->UpdatingFromUI)
    {
        auto* devt = static_cast<QDynamicPropertyChangeEvent*>(e);
        if (QString::fromLatin1(devt->propertyName()) == this->EndpointPropName)
        {
            this->rebuild();
            return true;
        }
    }
    return this->Superclass::event(e);
}

void pqSHYXEndClipperEndpointTable::apply()
{
    auto* ivp = this->proxy()
        ? vtkSMIntVectorProperty::SafeDownCast(this->proxy()->GetProperty("EndpointTangentDepths"))
        : nullptr;
    if (ivp && ivp->GetNumberOfUncheckedElements() > 0 && this->Model && this->Model->rowCount() > 0)
    {
        this->writeDepths(true);
    }
    auto* offsets = this->proxy()
        ? vtkSMDoubleVectorProperty::SafeDownCast(this->proxy()->GetProperty("EndpointClipOffsets"))
        : nullptr;
    if (offsets && offsets->GetNumberOfUncheckedElements() > 0 && this->Model &&
        this->Model->rowCount() > 0)
    {
        this->writeOffsets(true);
    }
    this->Superclass::apply();
    if (this->proxy())
    {
        this->proxy()->UpdateVTKObjects();
    }
}

void pqSHYXEndClipperEndpointTable::reset()
{
    this->Superclass::reset();
    if (this->proxy())
    {
        if (auto* ivp = vtkSMIntVectorProperty::SafeDownCast(
                this->proxy()->GetProperty("EndpointTangentDepths")))
        {
            ivp->ClearUncheckedElements();
        }
        if (auto* offsets = vtkSMDoubleVectorProperty::SafeDownCast(
                this->proxy()->GetProperty("EndpointClipOffsets")))
        {
            offsets->ClearUncheckedElements();
        }
    }
    this->rebuild();
}

void pqSHYXEndClipperEndpointTable::onItemChanged(QStandardItem* item)
{
    if (!item || this->Updating)
    {
        return;
    }
    if (item->column() == kColName)
    {
        this->writeStatus();
        this->refreshHeader();
        this->refreshScanButton();
    }
    else if (item->column() == kColDepth)
    {
        this->writeDepths(false);
    }
    else if (item->column() == kColOffset)
    {
        this->writeOffsets(false);
    }
}

void pqSHYXEndClipperEndpointTable::onPackedChanged()
{
    if (this->Updating || !this->View)
    {
        return;
    }
    if (this->interactiveOverrideActive())
    {
        const QModelIndex current = this->View->currentIndex();
        if (current.isValid() &&
            (current.column() == kColDepth || current.column() == kColOffset))
        {
            this->View->setCurrentIndex(current.siblingAtColumn(kColName));
        }
    }
    this->updateNumericColumns();
}

void pqSHYXEndClipperEndpointTable::rebuild()
{
    if (!this->Model)
    {
        return;
    }

    QScopedValueRollback<bool> guard(this->Updating, true);
    const int selectedId = this->currentEndpointId();
    const int fallback = this->fallbackDepth();
    const double fallbackOffset = this->fallbackOffset();

    std::map<int, int> savedDepth;
    std::map<int, double> savedOffset;
    if (this->proxy())
    {
        auto* ivp =
            vtkSMIntVectorProperty::SafeDownCast(this->proxy()->GetProperty("EndpointTangentDepths"));
        if (ivp)
        {
            unsigned int count = ivp->GetNumberOfUncheckedElements();
            const bool useUnchecked = count > 0;
            if (!useUnchecked)
            {
                count = ivp->GetNumberOfElements();
            }
            count = (count / 2) * 2;
            for (unsigned int i = 0; i < count; i += 2)
            {
                const int id = useUnchecked ? ivp->GetUncheckedElement(i) : ivp->GetElement(i);
                const int depth =
                    useUnchecked ? ivp->GetUncheckedElement(i + 1) : ivp->GetElement(i + 1);
                if (id > 0)
                {
                    savedDepth[id] = clampDepth(depth);
                }
            }
        }
        auto* offsets =
            vtkSMDoubleVectorProperty::SafeDownCast(this->proxy()->GetProperty("EndpointClipOffsets"));
        if (offsets)
        {
            unsigned int count = offsets->GetNumberOfUncheckedElements();
            const bool useUnchecked = count > 0;
            if (!useUnchecked)
            {
                count = offsets->GetNumberOfElements();
            }
            count = (count / 2) * 2;
            for (unsigned int i = 0; i < count; i += 2)
            {
                const double idValue =
                    useUnchecked ? offsets->GetUncheckedElement(i) : offsets->GetElement(i);
                const double offset =
                    useUnchecked ? offsets->GetUncheckedElement(i + 1) : offsets->GetElement(i + 1);
                const int id = static_cast<int>(std::lround(idValue));
                if (id > 0 && std::isfinite(offset))
                {
                    savedOffset[id] = offset;
                }
            }
        }
    }

    const QVariant raw = this->property(this->EndpointPropName.toUtf8().data());
    const QList<QList<QVariant>> rows = raw.value<QList<QList<QVariant>>>();

    this->Model->removeRows(0, this->Model->rowCount());
    int restoreRow = -1;
    for (const QList<QVariant>& tuple : rows)
    {
        if (tuple.size() < 2)
        {
            continue;
        }
        const QString name = tuple[0].toString();
        if (name.isEmpty())
        {
            continue;
        }
        const int id = endpointIdFromLabel(name);
        const bool checked = tuple[1].toBool();
        const auto found = savedDepth.find(id);
        const int depth = found != savedDepth.end() ? found->second : fallback;
        const auto foundOffset = savedOffset.find(id);
        const double offset = foundOffset != savedOffset.end() ? foundOffset->second : fallbackOffset;

        auto* nameItem = new QStandardItem(name);
        nameItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable |
            Qt::ItemNeverHasChildren);
        nameItem->setCheckState(checked ? Qt::Checked : Qt::Unchecked);
        nameItem->setData(id, kRoleEndpointId);

        auto* depthItem = new QStandardItem(QString::number(depth));
        depthItem->setData(depth, Qt::EditRole);
        depthItem->setTextAlignment(Qt::AlignCenter);
        depthItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsEditable |
            Qt::ItemNeverHasChildren);

        auto* offsetItem = new QStandardItem(formatOffset(offset));
        offsetItem->setData(offset, Qt::EditRole);
        offsetItem->setTextAlignment(Qt::AlignCenter);
        offsetItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsEditable |
            Qt::ItemNeverHasChildren);

        auto* zoomItem = new QStandardItem();
        zoomItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemNeverHasChildren);

        const int row = this->Model->rowCount();
        QList<QStandardItem*> rowItems;
        rowItems << nameItem << depthItem << offsetItem << zoomItem;
        this->Model->appendRow(rowItems);
        this->placeZoomButton(row);
        if (id > 0 && id == selectedId)
        {
            restoreRow = row;
        }
    }

    if (restoreRow >= 0)
    {
        this->View->setCurrentIndex(this->Model->index(restoreRow, kColName));
    }
    this->refreshHeader();
    this->updateNumericColumns();
}

void pqSHYXEndClipperEndpointTable::writeStatus()
{
    if (!this->Model || this->EndpointPropName.isEmpty())
    {
        return;
    }

    QList<QList<QVariant>> rows;
    rows.reserve(this->Model->rowCount());
    for (int r = 0; r < this->Model->rowCount(); ++r)
    {
        auto* item = this->Model->item(r, kColName);
        if (!item)
        {
            continue;
        }
        const QString name = item->text();
        if (name.isEmpty())
        {
            continue;
        }
        const bool checked = item->checkState() == Qt::Checked;
        rows.push_back({ QVariant(name), QVariant(checked ? 1 : 0) });
    }

    QVariant value;
    value.setValue(rows);
    {
        QScopedValueRollback<bool> guard(this->UpdatingFromUI, true);
        this->setProperty(this->EndpointPropName.toUtf8().data(), value);
    }
    Q_EMIT this->endpointStatusChanged();
}

void pqSHYXEndClipperEndpointTable::writeDepths(bool pushChecked)
{
    auto* ivp = this->proxy()
        ? vtkSMIntVectorProperty::SafeDownCast(this->proxy()->GetProperty("EndpointTangentDepths"))
        : nullptr;
    if (!ivp || !this->Model || this->Model->rowCount() == 0)
    {
        return;
    }

    const int fallback = this->fallbackDepth();
    std::vector<int> packed;
    packed.reserve(static_cast<std::size_t>(this->Model->rowCount()) * 2);
    for (int r = 0; r < this->Model->rowCount(); ++r)
    {
        auto* nameItem = this->Model->item(r, kColName);
        if (!nameItem)
        {
            continue;
        }
        const int id = nameItem->data(kRoleEndpointId).toInt();
        if (id < 1)
        {
            continue;
        }
        packed.push_back(id);
        packed.push_back(depthOfItem(this->Model->item(r, kColDepth), fallback));
    }
    if (packed.empty())
    {
        return;
    }

    const unsigned int n = static_cast<unsigned int>(packed.size());
    if (pushChecked)
    {
        ivp->SetElements(packed.data(), n);
        ivp->ClearUncheckedElements();
        return;
    }

    const unsigned int existing = ivp->GetNumberOfUncheckedElements();
    if (existing == n)
    {
        bool same = true;
        for (unsigned int i = 0; i < n; ++i)
        {
            if (ivp->GetUncheckedElement(i) != packed[static_cast<std::size_t>(i)])
            {
                same = false;
                break;
            }
        }
        if (same)
        {
            return;
        }
    }
    ivp->SetUncheckedElements(packed.data(), n);
    Q_EMIT this->changeAvailable();
    QTimer::singleShot(0, this, [this]() {
        if (!this->Updating)
        {
            Q_EMIT this->changeFinished();
        }
    });
}

void pqSHYXEndClipperEndpointTable::writeOffsets(bool pushChecked)
{
    auto* dvp = this->proxy()
        ? vtkSMDoubleVectorProperty::SafeDownCast(this->proxy()->GetProperty("EndpointClipOffsets"))
        : nullptr;
    if (!dvp || !this->Model || this->Model->rowCount() == 0)
    {
        return;
    }

    const double fallback = this->fallbackOffset();
    std::vector<double> packed;
    packed.reserve(static_cast<std::size_t>(this->Model->rowCount()) * 2);
    for (int r = 0; r < this->Model->rowCount(); ++r)
    {
        auto* nameItem = this->Model->item(r, kColName);
        if (!nameItem)
        {
            continue;
        }
        const int id = nameItem->data(kRoleEndpointId).toInt();
        if (id < 1)
        {
            continue;
        }
        packed.push_back(static_cast<double>(id));
        packed.push_back(offsetOfItem(this->Model->item(r, kColOffset), fallback));
    }
    if (packed.empty())
    {
        return;
    }

    const unsigned int n = static_cast<unsigned int>(packed.size());
    if (pushChecked)
    {
        dvp->SetElements(packed.data(), n);
        dvp->ClearUncheckedElements();
        return;
    }

    const unsigned int existing = dvp->GetNumberOfUncheckedElements();
    bool same = existing == n;
    for (unsigned int i = 0; same && i < n; ++i)
    {
        if (std::abs(dvp->GetUncheckedElement(i) - packed[static_cast<std::size_t>(i)]) > 1e-12)
        {
            same = false;
        }
    }
    if (same)
    {
        return;
    }
    dvp->SetUncheckedElements(packed.data(), n);
    Q_EMIT this->changeAvailable();
    QTimer::singleShot(0, this, [this]() {
        if (!this->Updating)
        {
            Q_EMIT this->changeFinished();
        }
    });
}

void pqSHYXEndClipperEndpointTable::toggleAllChecks()
{
    if (!this->Model || this->Model->rowCount() == 0)
    {
        return;
    }
    const bool check = this->columnCheckState() != Qt::Checked;
    {
        QSignalBlocker blocker(this->Model);
        for (int r = 0; r < this->Model->rowCount(); ++r)
        {
            if (auto* item = this->Model->item(r, kColName))
            {
                item->setCheckState(check ? Qt::Checked : Qt::Unchecked);
            }
        }
    }
    this->writeStatus();
    this->refreshHeader();
    this->refreshScanButton();
}

void pqSHYXEndClipperEndpointTable::refreshHeader()
{
    if (this->View && this->View->header())
    {
        this->View->header()->viewport()->update();
    }
}

void pqSHYXEndClipperEndpointTable::updateHint()
{
    if (!this->Hint)
    {
        return;
    }
    const int n = this->Model ? this->Model->rowCount() : 0;
    if (n == 0)
    {
        this->Hint->setText(tr("Apply once to list centerline endpoints. "
                               "Each row has its own Tangent Depth (1-10) and Clip Offset. "
                               "The last button aims the camera at that opening."));
    }
    else if (this->interactiveOverrideActive())
    {
        this->Hint->setText(tr("Interactive cut planes are saved, so Tangent Depth and Clip Offset "
                               "are not used. Select a row to edit its plane. "
                               "The last button aims the camera at that opening."));
    }
    else
    {
        this->Hint->setText(tr("Check a row to clip it. Tangent Depth and Clip Offset are per endpoint. "
                               "Select a row to show its cut plane. "
                               "The last button aims the camera at that opening."));
    }
}

void pqSHYXEndClipperEndpointTable::updateNumericColumns()
{
    if (!this->Model)
    {
        this->updateHint();
        return;
    }

    const bool ignored = this->interactiveOverrideActive();
    const QString ignoredTip =
        tr("Not used while interactive cut planes are saved for every endpoint.");
    QSignalBlocker blocker(this->Model);
    for (int r = 0; r < this->Model->rowCount(); ++r)
    {
        for (int column : { kColDepth, kColOffset })
        {
            auto* item = this->Model->item(r, column);
            if (!item)
            {
                continue;
            }
            Qt::ItemFlags flags =
                Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemNeverHasChildren;
            if (!ignored)
            {
                flags |= Qt::ItemIsEditable;
            }
            item->setFlags(flags);
            item->setForeground(ignored ? QBrush(QColor(140, 140, 140)) : QBrush());
            if (ignored)
            {
                item->setToolTip(ignoredTip);
            }
            else if (item->toolTip() == ignoredTip)
            {
                item->setToolTip(QString());
            }
        }
    }
    this->updateHint();
    this->refreshScanButton();
}

void pqSHYXEndClipperEndpointTable::refreshScanButton()
{
    if (!this->ScanButton)
    {
        return;
    }
    const QString scanTip = tr(
        "Scan every checked endpoint on its own thread. Each thread clips only that opening, "
        "with the plane origin fixed on the leaf, from depth 1 up to the first branch point or 10. "
        "The depth kept is the start of the 0.5% area plateau. Apply afterwards to clip.");
    if (this->interactiveOverrideActive())
    {
        this->ScanButton->setEnabled(false);
        this->ScanButton->setToolTip(
            tr("Not used while interactive cut planes are saved for every endpoint."));
        return;
    }
    bool anyChecked = false;
    if (this->Model)
    {
        for (int row = 0; row < this->Model->rowCount(); ++row)
        {
            auto* item = this->Model->item(row, kColName);
            if (item && item->checkState() == Qt::Checked)
            {
                anyChecked = true;
                break;
            }
        }
    }
    this->ScanButton->setEnabled(anyChecked);
    this->ScanButton->setToolTip(anyChecked
            ? scanTip
            : tr("Check an endpoint to scan its tangent depth."));
}

void pqSHYXEndClipperEndpointTable::onScanTangentDepths()
{
    if (!this->proxy() || !this->ScanButton || this->interactiveOverrideActive())
    {
        return;
    }
    this->writeStatus();
    this->proxy()->UpdateVTKObjects();
    this->ScanButton->setEnabled(false);
    QApplication::setOverrideCursor(Qt::WaitCursor);
    QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);

    this->proxy()->InvokeCommand("ScanCheckedTangentDepths");

    QString text;
    if (auto* result = vtkSMStringVectorProperty::SafeDownCast(
            this->proxy()->GetProperty("TangentDepthScanResult")))
    {
        if (auto* source = vtkSMSourceProxy::SafeDownCast(this->proxy()))
        {
            source->UpdatePropertyInformation(result);
        }
        else
        {
            this->proxy()->UpdatePropertyInformation();
        }
        if (result->GetNumberOfElements() > 0 && result->GetElement(0))
        {
            text = QString::fromUtf8(result->GetElement(0)).trimmed();
        }
    }

    QApplication::restoreOverrideCursor();

    if (text == QLatin1String("nodata"))
    {
        pqSHYXStatusNotifier::error(
            tr("Scan Tangent Depths needs a mesh and a centerline. Apply once, then scan."));
        this->refreshScanButton();
        return;
    }
    if (text == QLatin1String("packed"))
    {
        pqSHYXStatusNotifier::warning(
            tr("Interactive cut planes are saved, so tangent depth is not used."));
        this->refreshScanButton();
        return;
    }
    if (text.isEmpty() || text == QLatin1String("none"))
    {
        pqSHYXStatusNotifier::warning(tr("No checked endpoint was available to scan."));
        this->refreshScanButton();
        return;
    }

    const QStringList tokens = text.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
    if (tokens.size() % 3 != 0)
    {
        pqSHYXStatusNotifier::error(tr("Tangent depth scan returned an unreadable result."));
        this->refreshScanButton();
        return;
    }

    int scanned = 0;
    QStringList stuckIds;
    QStringList failedIds;
    {
        QSignalBlocker blocker(this->Model);
        for (int i = 0; i + 2 < tokens.size(); i += 3)
        {
            bool idOk = false;
            bool depthOk = false;
            const int id = tokens.at(i).toInt(&idOk);
            const int depth = tokens.at(i + 1).toInt(&depthOk);
            const bool stuck = tokens.at(i + 2).toInt() != 0;
            if (!idOk || !depthOk || id < 1)
            {
                continue;
            }
            for (int row = 0; row < this->Model->rowCount(); ++row)
            {
                auto* nameItem = this->Model->item(row, kColName);
                auto* depthItem = this->Model->item(row, kColDepth);
                if (!nameItem || !depthItem || nameItem->data(kRoleEndpointId).toInt() != id)
                {
                    continue;
                }
                if (depth < 1)
                {
                    failedIds.append(QString::number(id));
                    depthItem->setToolTip(tr("No opening area at any tangent depth."));
                    break;
                }
                const int kept = clampDepth(depth);
                depthItem->setText(QString::number(kept));
                depthItem->setData(kept, Qt::EditRole);
                if (stuck)
                {
                    stuckIds.append(QString::number(id));
                    depthItem->setToolTip(tr(
                        "Section area was still falling at depth %1, the branch limit. "
                        "This is the bound, not a plateau.")
                            .arg(kept));
                }
                else
                {
                    depthItem->setToolTip(QString());
                }
                ++scanned;
                break;
            }
        }
    }
    if (scanned > 0)
    {
        this->writeDepths(false);
    }
    if (scanned > 0)
    {
        pqSHYXStatusNotifier::info(tr("Scanned %1 checked endpoint(s). Apply to clip with the new "
                                      "tangent depths.")
                .arg(scanned));
    }
    if (!stuckIds.isEmpty())
    {
        pqSHYXStatusNotifier::warning(
            tr("Endpoint %1: tangent depth hit the branch limit while section area was still falling.")
                .arg(stuckIds.join(QStringLiteral(", "))));
    }
    if (!failedIds.isEmpty())
    {
        pqSHYXStatusNotifier::warning(
            tr("Endpoint %1: no opening area, depth left unchanged.").arg(failedIds.join(QStringLiteral(", "))));
    }
    if (scanned == 0 && failedIds.isEmpty())
    {
        pqSHYXStatusNotifier::error(tr("Tangent depth scan did not match any endpoint row."));
    }
    this->refreshScanButton();
}

bool pqSHYXEndClipperEndpointTable::interactiveOverrideActive() const
{
    if (!this->proxy() || !this->Model || this->Model->rowCount() == 0)
    {
        return false;
    }
    auto* packed =
        vtkSMStringVectorProperty::SafeDownCast(this->proxy()->GetProperty("InteractiveCutPacked"));
    if (!packed || packed->GetNumberOfElements() < 1 || !packed->GetElement(0))
    {
        return false;
    }
    const int n = countPackedDoubles(QString::fromUtf8(packed->GetElement(0)));
    return n == 6 * this->Model->rowCount();
}

Qt::CheckState pqSHYXEndClipperEndpointTable::columnCheckState() const
{
    if (!this->Model || this->Model->rowCount() == 0)
    {
        return Qt::Unchecked;
    }
    int checked = 0;
    const int total = this->Model->rowCount();
    for (int r = 0; r < total; ++r)
    {
        auto* item = this->Model->item(r, kColName);
        if (item && item->checkState() == Qt::Checked)
        {
            ++checked;
        }
    }
    if (checked == 0)
    {
        return Qt::Unchecked;
    }
    if (checked == total)
    {
        return Qt::Checked;
    }
    return Qt::PartiallyChecked;
}

int pqSHYXEndClipperEndpointTable::fallbackDepth() const
{
    int depth = 1;
    if (this->proxy())
    {
        if (auto* ivp = vtkSMIntVectorProperty::SafeDownCast(this->proxy()->GetProperty("TangentDepth")))
        {
            if (ivp->GetNumberOfElements() > 0)
            {
                depth = ivp->GetElement(0);
            }
        }
    }
    return clampDepth(depth);
}

double pqSHYXEndClipperEndpointTable::fallbackOffset() const
{
    double offset = 0.0;
    if (this->proxy())
    {
        if (auto* dvp = vtkSMDoubleVectorProperty::SafeDownCast(this->proxy()->GetProperty("ClipOffset")))
        {
            if (dvp->GetNumberOfElements() > 0)
            {
                offset = dvp->GetElement(0);
            }
        }
    }
    return std::isfinite(offset) ? offset : 0.0;
}

int pqSHYXEndClipperEndpointTable::currentEndpointId() const
{
    if (!this->View || !this->Model)
    {
        return -1;
    }
    const QModelIndex current = this->View->currentIndex();
    if (!current.isValid())
    {
        return -1;
    }
    auto* item = this->Model->item(current.row(), kColName);
    if (!item)
    {
        return -1;
    }
    return item->data(kRoleEndpointId).toInt();
}

bool pqSHYXEndClipperEndpointTable::endpointFrame(
    int endpointId, double origin[3], double normal[3]) const
{
    if (!this->proxy() || !this->Model || endpointId < 1)
    {
        return false;
    }
    const int index = endpointId - 1;
    if (index >= this->Model->rowCount())
    {
        return false;
    }

    if (this->interactiveOverrideActive())
    {
        auto* packedProp = vtkSMStringVectorProperty::SafeDownCast(
            this->proxy()->GetProperty("InteractiveCutPacked"));
        std::vector<double> packed;
        if (packedProp && packedProp->GetElement(0) &&
            parsePackedDoubles(QString::fromUtf8(packedProp->GetElement(0)), packed) &&
            static_cast<int>(packed.size()) >= 6 * (index + 1))
        {
            origin[0] = packed[static_cast<std::size_t>(6 * index)];
            origin[1] = packed[static_cast<std::size_t>(6 * index + 1)];
            origin[2] = packed[static_cast<std::size_t>(6 * index + 2)];
            normal[0] = packed[static_cast<std::size_t>(6 * index + 3)] - origin[0];
            normal[1] = packed[static_cast<std::size_t>(6 * index + 4)] - origin[1];
            normal[2] = packed[static_cast<std::size_t>(6 * index + 5)] - origin[2];
            return vtkMath::Normalize(normal) > 1e-15;
        }
    }

    auto* source = vtkSMSourceProxy::SafeDownCast(this->proxy());
    vtkAlgorithm* algorithm = source ? vtkAlgorithm::SafeDownCast(source->GetClientSideObject()) : nullptr;
    auto* viz = algorithm ? vtkPolyData::SafeDownCast(algorithm->GetOutputDataObject(1)) : nullptr;
    if (!viz || 2 * index + 1 >= viz->GetNumberOfPoints())
    {
        return false;
    }
    double handle[3];
    viz->GetPoint(2 * index, origin);
    viz->GetPoint(2 * index + 1, handle);
    normal[0] = handle[0] - origin[0];
    normal[1] = handle[1] - origin[1];
    normal[2] = handle[2] - origin[2];
    return vtkMath::Normalize(normal) > 1e-15;
}

void pqSHYXEndClipperEndpointTable::placeZoomButton(int row)
{
    if (!this->View || !this->Model || row < 0 || row >= this->Model->rowCount())
    {
        return;
    }
    auto* button = new QToolButton(this->View);
    button->setAutoRaise(true);
    button->setIcon(QIcon(QStringLiteral(":/pqWidgets/Icons/pqZoomToData.svg")));
    button->setToolTip(tr("Zoom to this endpoint"));
    button->setFocusPolicy(Qt::NoFocus);
    button->setAutoFillBackground(false);
    this->View->setIndexWidget(this->Model->index(row, kColZoom), button);
    QObject::connect(button, &QToolButton::clicked, this, [this, row]() {
        if (!this->Model || !this->View || row < 0 || row >= this->Model->rowCount())
        {
            return;
        }
        const QModelIndex nameIndex = this->Model->index(row, kColName);
        this->View->setCurrentIndex(nameIndex);
        this->alignCameraToRow(nameIndex);
    });
}

void pqSHYXEndClipperEndpointTable::alignCameraToRow(const QModelIndex& index)
{
    if (!index.isValid() || !this->Model)
    {
        return;
    }
    auto* nameItem = this->Model->item(index.row(), kColName);
    if (!nameItem)
    {
        return;
    }
    const int endpointId = nameItem->data(kRoleEndpointId).toInt();
    double origin[3] = { 0.0, 0.0, 0.0 };
    double normal[3] = { 0.0, 0.0, 1.0 };
    if (!this->endpointFrame(endpointId, origin, normal))
    {
        return;
    }

    pqRenderView* renderView = qobject_cast<pqRenderView*>(this->view());
    if (!renderView)
    {
        renderView = qobject_cast<pqRenderView*>(pqActiveObjects::instance().activeView());
    }
    vtkSMProxy* viewProxy = renderView ? renderView->getProxy() : nullptr;
    if (!viewProxy || !viewProxy->GetProperty("CameraPosition") ||
        !viewProxy->GetProperty("CameraFocalPoint") || !viewProxy->GetProperty("CameraViewUp"))
    {
        return;
    }

    double position[3] = { 0.0, 0.0, 0.0 };
    double focal[3] = { 0.0, 0.0, 0.0 };
    double up[3] = { 0.0, 0.0, 1.0 };
    vtkSMPropertyHelper(viewProxy, "CameraPosition").Get(position, 3);
    vtkSMPropertyHelper(viewProxy, "CameraFocalPoint").Get(focal, 3);
    vtkSMPropertyHelper(viewProxy, "CameraViewUp").Get(up, 3);

    // Opening diameter fills about 60% of the shorter view side.
    constexpr double kOpeningFill = 0.6;
    const double radius =
        openingRadius(vtkSMSourceProxy::SafeDownCast(this->proxy()), endpointId, origin, normal);
    double distance = 0.0;
    if (radius > 1e-8)
    {
        double viewAngle = 30.0;
        if (vtkSMProperty* angleProp = viewProxy->GetProperty("CameraViewAngle"))
        {
            viewAngle = vtkSMPropertyHelper(angleProp).GetAsDouble();
        }
        if (!(viewAngle > 1.0 && viewAngle < 179.0))
        {
            viewAngle = 30.0;
        }
        int pixelWidth = 1;
        int pixelHeight = 1;
        if (QWidget* widget = renderView->widget())
        {
            pixelWidth = std::max(1, widget->width());
            pixelHeight = std::max(1, widget->height());
        }
        const double aspect = static_cast<double>(pixelWidth) / static_cast<double>(pixelHeight);
        const double tanVertical = std::tan(vtkMath::RadiansFromDegrees(viewAngle) * 0.5);
        const double tanLimit = std::max(1e-4, std::min(tanVertical, tanVertical * aspect));
        distance = radius / (kOpeningFill * tanLimit);

        int parallel = 0;
        if (vtkSMProperty* parallelProp = viewProxy->GetProperty("CameraParallelProjection"))
        {
            parallel = vtkSMPropertyHelper(parallelProp).GetAsInt();
        }
        if (parallel && viewProxy->GetProperty("CameraParallelScale"))
        {
            const double parallelScale =
                radius / (kOpeningFill * std::max(std::min(1.0, aspect), 1e-4));
            vtkSMPropertyHelper(viewProxy, "CameraParallelScale").Set(parallelScale);
        }
    }
    else
    {
        const double dx = position[0] - focal[0];
        const double dy = position[1] - focal[1];
        const double dz = position[2] - focal[2];
        distance = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (!(distance > 1e-8))
        {
            double bounds[6] = { 0.0, 1.0, 0.0, 1.0, 0.0, 1.0 };
            if (vtkPVDataInformation* info = vtkSMSourceProxy::SafeDownCast(this->proxy())
                    ? vtkSMSourceProxy::SafeDownCast(this->proxy())->GetDataInformation(0)
                    : nullptr)
            {
                info->GetBounds(bounds);
            }
            const double sx = bounds[1] - bounds[0];
            const double sy = bounds[3] - bounds[2];
            const double sz = bounds[5] - bounds[4];
            distance = std::max(1.0, 0.35 * std::sqrt(sx * sx + sy * sy + sz * sz));
        }
    }

    position[0] = origin[0] + distance * normal[0];
    position[1] = origin[1] + distance * normal[1];
    position[2] = origin[2] + distance * normal[2];

    const double viewDir[3] = { -normal[0], -normal[1], -normal[2] };
    if (vtkMath::Normalize(up) < 1e-15 || std::fabs(vtkMath::Dot(up, viewDir)) > 0.99)
    {
        up[0] = 0.0;
        up[1] = 0.0;
        up[2] = 1.0;
        if (std::fabs(viewDir[2]) > 0.9)
        {
            up[1] = 1.0;
            up[2] = 0.0;
        }
    }
    const double along = vtkMath::Dot(up, viewDir);
    up[0] -= along * viewDir[0];
    up[1] -= along * viewDir[1];
    up[2] -= along * viewDir[2];
    if (vtkMath::Normalize(up) < 1e-15)
    {
        return;
    }

    vtkSMPropertyHelper(viewProxy, "CameraFocalPoint").Set(origin, 3);
    vtkSMPropertyHelper(viewProxy, "CameraPosition").Set(position, 3);
    vtkSMPropertyHelper(viewProxy, "CameraViewUp").Set(up, 3);
    viewProxy->UpdateVTKObjects();
    renderView->setCenterOfRotation(origin);
    renderView->render();
}
