#include "pqSHYXHoleFillOpeningTable.h"
#include "pqArrayListDomain.h"
#include "pqActiveObjects.h"
#include "pqRenderView.h"
#include <vtkMath.h>
#include <vtkSMArraySelectionDomain.h>
#include <vtkSMPropertyHelper.h>
#include <vtkSMProxy.h>
#include <vtkSMStringVectorProperty.h>
#include <vtkSMSourceProxy.h>
#include <vtkSMSessionProxyManager.h>
#include <vtkSMUncheckedPropertyHelper.h>
#include <vtkSmartPointer.h>
#include <QCheckBox>
#include <QFormLayout>
#include <QSpinBox>
#include <QHeaderView>
#include <QHash>
#include <QSignalBlocker>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QTableWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <locale>
#include <sstream>

pqSHYXHoleFillOpeningTable::pqSHYXHoleFillOpeningTable(
  vtkSMProxy* proxy, vtkSMPropertyGroup*, QWidget* parent)
  : Superclass(proxy, parent)
{
  this->RebuildTimer = new QTimer(this);
  this->RebuildTimer->setSingleShot(true);
  connect(this->RebuildTimer, &QTimer::timeout, this, &pqSHYXHoleFillOpeningTable::rebuild);
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setAlignment(Qt::AlignTop);
  auto* enabled = new QCheckBox(tr("Detect all openings"), this);
  enabled->setObjectName("EnableOpeningSelection");
  enabled->setToolTip(tr("Choose which openings to fill after optional selection removal. When unchecked, Apply fills all openings if Remove selection is off, or only repairs its selected region if on."));
  layout->addWidget(enabled);
  this->addPropertyLink(enabled, "checked", SIGNAL(toggled(bool)),
    proxy->GetProperty("EnableOpeningSelection"));
  auto* details = new QWidget(this);
  details->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
  auto* detailsLayout = new QVBoxLayout(details);
  detailsLayout->setContentsMargins(0, 0, 0, 0);
  detailsLayout->setAlignment(Qt::AlignTop);
  layout->addWidget(details);
  connect(enabled, &QCheckBox::toggled, details, &QWidget::setVisible);
  details->setVisible(enabled->isChecked());
  connect(enabled, &QCheckBox::clicked, this, [this](bool checked) {
    if (checked) { this->discoverOpenings(); }
  });
  auto* tip = new QLabel(tr("Openings are detected when this option is checked. Use Refresh openings to detect again. Check rims, then Apply to fill. "
    "Area is projected area in squared input units. Click the Area header to sort."), this);
  tip->setWordWrap(true);
  tip->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
  detailsLayout->addWidget(tip);
  this->Table = new QTableWidget(0, 5, this);
  this->Table->setObjectName("SHYXHoleFillOpeningTable");
  this->Table->setHorizontalHeaderLabels({tr("Fill"), tr("Opening"), tr("Area"), tr("Points"), tr("Locate")});
  this->Table->verticalHeader()->hide();
  this->Table->setEditTriggers(QAbstractItemView::NoEditTriggers);
  this->Table->setSelectionBehavior(QAbstractItemView::SelectRows);
  this->Table->setMinimumHeight(140);
  this->Table->setMaximumHeight(340);
  this->Table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
  this->Table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
  this->Table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Interactive);
  this->Table->horizontalHeader()->resizeSection(2, 100);
  this->Table->setSortingEnabled(true);
  this->Table->sortItems(2, Qt::DescendingOrder);
  detailsLayout->addWidget(this->Table);
  auto* buttons = new QHBoxLayout;
  auto* refresh = new QPushButton(tr("Refresh openings"), this);
  refresh->setObjectName("RefreshOpenings");
  refresh->setToolTip(tr("Force opening detection using current input and pending settings. "
    "Keep checks on unchanged rims; new rims start unchecked. Does not apply or fill."));
  connect(refresh, &QPushButton::clicked, this, [this] { this->discoverOpenings(true); });
  buttons->addWidget(refresh);
  for (bool checked : {true, false})
  {
    auto* button = new QPushButton(checked ? tr("Select all") : tr("Clear all"), this);
    connect(button, &QPushButton::clicked, this, [this, checked] { this->setAllChecks(checked); });
    buttons->addWidget(button);
  }
  buttons->addStretch();
  detailsLayout->addLayout(buttons);
  this->FairingControls = new QWidget(this);
  this->FairingControls->setObjectName("HoleFillFairingControls");
  auto* fairingLayout = new QFormLayout(this->FairingControls);
  fairingLayout->setContentsMargins(0, 0, 0, 0);
  auto* continuity = new QSpinBox(this->FairingControls);
  continuity->setObjectName("FairingContinuity");
  continuity->setRange(0, 2);
  continuity->setToolTip(tr("Continuity of all filled patches: 0 = C0, 1 = C1, 2 = C2."));
  fairingLayout->addRow(tr("Fairing Continuity"), continuity);
  this->addPropertyLink(continuity, "value", SIGNAL(valueChanged(int)),
    proxy->GetProperty("FairingContinuity"));
  layout->addWidget(this->FairingControls);
  connect(this->Table, &QTableWidget::itemChanged, this, [this] { this->writeChecks(); });
  auto* prop = proxy->GetProperty("OpeningStatus");
  if (prop)
  {
    auto* domain = prop->FindDomain<vtkSMArraySelectionDomain>();
    if (domain) { new pqArrayListDomain(this, "openingStatus", proxy, prop, domain); }
    this->addPropertyLink(this, "openingStatus", SIGNAL(openingStatusChanged()), prop);
  }
  this->setChangeAvailableAsChangeFinished(true);
}

pqSHYXHoleFillOpeningTable::~pqSHYXHoleFillOpeningTable() = default;

// Reuse an unregistered metadata-only probe while input/settings stay unchanged.
// The edited filter's properties and output stay untouched until Apply.
void pqSHYXHoleFillOpeningTable::discoverOpenings(bool force)
{
  vtkSMUncheckedPropertyHelper input(this->proxy(), "Input");
  if (input.GetNumberOfElements() == 0 || !input.GetAsProxy()) { return; }
  if (!this->PreviewProbe)
  {
    this->PreviewProbe.TakeReference(vtkSMSourceProxy::SafeDownCast(
      this->proxy()->GetSessionProxyManager()->NewProxy("filters", "SHYXHoleFillFilter")));
  }
  auto* probe = this->PreviewProbe.GetPointer();
  if (!probe) { return; }
  vtkSMPropertyHelper(probe, "Input").Set(input.GetAsProxy(), input.GetOutputPort());
  for (const char* name : { "UseSelection", "RepairPolygonSoup" })
  {
    vtkSMPropertyHelper(probe, name).Set(
      vtkSMUncheckedPropertyHelper(this->proxy(), name).GetAsInt());
  }
  vtkSMUncheckedPropertyHelper selection(this->proxy(), "Selection");
  if (selection.GetNumberOfElements() && selection.GetAsProxy())
  {
    vtkSMPropertyHelper(probe, "Selection").Set(selection.GetAsProxy(), selection.GetOutputPort());
  }
  else
  {
    vtkSMPropertyHelper(probe, "Selection").RemoveAllValues();
  }
  vtkSMPropertyHelper(probe, "EnableOpeningSelection").Set(1);
  vtkSMPropertyHelper(probe, "DetectOpeningsOnly").Set(1);
  if (force)
  {
    // Invalidate the VTK executive too; MarkDirty alone only invalidates SM metadata.
    vtkSMPropertyHelper revision(probe, "OpeningDetectionRevision");
    revision.Set(revision.GetAsInt() ^ 1);
  }
  probe->UpdateVTKObjects();
  probe->UpdatePipeline();
  probe->UpdatePropertyInformation();
  auto* frames = vtkSMStringVectorProperty::SafeDownCast(probe->GetProperty("OpeningMetadata"));
  const QString data = frames && frames->GetNumberOfElements() && frames->GetElement(0)
    ? QString::fromUtf8(frames->GetElement(0)) : QString();
  if (this->HavePreview && data == this->PreviewMetadata) { return; }
  this->PreviewMetadata = data;
  this->HavePreview = true;

  const auto previous = this->Status.value<QList<QList<QVariant>>>();
  QHash<QString,bool> checks;
  checks.reserve(previous.size());
  for (const auto& tuple : previous)
  {
    if (tuple.size()>=2) { checks.insert(tuple[0].toString(),tuple[1].toBool()); }
  }
  QList<QList<QVariant>> rows;
  for (const auto& line : this->PreviewMetadata.split(QLatin1Char('\n'), Qt::SkipEmptyParts))
  {
    const int tab = line.indexOf(QLatin1Char('\t'));
    if (tab < 0) { continue; }
    const QString name = line.left(tab);
    const bool checked = checks.value(name,false);
    rows.push_back({name, checked ? 1 : 0});
  }
  // Supply the pending domain locally. Apply pushes the selected geometry keys
  // through vtkSIDataArraySelectionProperty; RequestData reconciles them with its rims.
  auto* prop = this->proxy()->GetProperty("OpeningStatus");
  if (auto* domain = prop->FindDomain<vtkSMArraySelectionDomain>())
  {
    domain->Update(probe->GetProperty("OpeningInfo"));
  }
  this->Status = QVariant::fromValue(rows);
  Q_EMIT this->openingStatusChanged();
  this->rebuild();
}

QString pqSHYXHoleFillOpeningTable::metadata()
{
  if (this->HavePreview) { return this->PreviewMetadata; }
  auto* frames = vtkSMStringVectorProperty::SafeDownCast(this->proxy()->GetProperty("OpeningMetadata"));
  if (!frames) { return {}; }
  this->proxy()->UpdatePropertyInformation(frames);
  return frames->GetNumberOfElements() && frames->GetElement(0)
    ? QString::fromUtf8(frames->GetElement(0)) : QString();
}

void pqSHYXHoleFillOpeningTable::apply()
{
  this->Superclass::apply();
  this->HavePreview = false;
}

void pqSHYXHoleFillOpeningTable::reset()
{
  this->HavePreview = false;
  this->Superclass::reset();
  auto* info = this->proxy()->GetProperty("OpeningInfo");
  this->proxy()->UpdatePropertyInformation(info);
  if (auto* domain = this->proxy()->GetProperty("OpeningStatus")->FindDomain<vtkSMArraySelectionDomain>())
  {
    domain->Update(info);
  }
  this->rebuild();
}

void pqSHYXHoleFillOpeningTable::setOpeningStatus(const QVariant& value)
{
  if (this->Status == value) { return; }
  this->Status = value;
  this->RebuildTimer->start(0);
}

void pqSHYXHoleFillOpeningTable::rebuild()
{
  this->RebuildTimer->stop();
  QScopedValueRollback<bool> guard(this->Updating, true);
  QSignalBlocker blocker(this->Table);
  const QString data = this->metadata();
  const auto statuses = this->Status.value<QList<QList<QVariant>>>();
  QHash<QString,bool> checks;
  checks.reserve(statuses.size());
  for (const auto& tuple : statuses)
  {
    if (tuple.size()>=2) { checks.insert(tuple[0].toString(),tuple[1].toBool()); }
  }
  const auto lines = data.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
  this->Table->setUpdatesEnabled(false);
  this->Table->setSortingEnabled(false);
  this->Table->setRowCount(0);
  this->Table->setRowCount(lines.size());
  int number = 0;
  for (const auto& line : lines)
  {
    const int tab = line.indexOf(QLatin1Char('\t'));
    if (tab < 0) { continue; }
    const QString name = line.left(tab);
    std::istringstream values(line.mid(tab + 1).toStdString());
    values.imbue(std::locale::classic());
    double area;
    int points;
    if (!(values >> area >> points) || !std::isfinite(area)) { continue; }
    const int row = number;
    auto* check = new QTableWidgetItem;
    check->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
    check->setData(Qt::UserRole, name);
    const bool enabled = checks.value(name,false);
    check->setCheckState(enabled ? Qt::Checked : Qt::Unchecked);
    this->Table->setItem(row, 0, check);
    auto* label = new QTableWidgetItem(tr("Opening %1").arg(++number));
    label->setToolTip(name);
    this->Table->setItem(row, 1, label);
    auto* areaItem = new QTableWidgetItem;
    areaItem->setData(Qt::DisplayRole, area);
    areaItem->setToolTip(tr("Magnitude of oriented boundary area; non-planar rims may have a larger actual fill area."));
    this->Table->setItem(row, 2, areaItem);
    auto* countItem = new QTableWidgetItem;
    countItem->setData(Qt::DisplayRole, points);
    this->Table->setItem(row, 3, countItem);
    auto* zoom = new QToolButton(this->Table);
    zoom->setIcon(QIcon(":/pqWidgets/Icons/pqZoomToData.svg"));
    zoom->setToolTip(tr("Zoom to Data"));
    zoom->setAccessibleName(tr("Locate %1").arg(label->text()));
    connect(zoom, &QToolButton::clicked, this, [this, name] { this->alignCameraToOpening(name); });
    this->Table->setCellWidget(row, 4, zoom);
  }
  this->Table->setRowCount(number);
  this->Table->setSortingEnabled(true);
  this->Table->setUpdatesEnabled(true);
}

void pqSHYXHoleFillOpeningTable::writeChecks()
{
  if (this->Updating) { return; }
  QList<QList<QVariant>> rows;
  for (int r = 0; r < this->Table->rowCount(); ++r)
  {
    auto* check = this->Table->item(r, 0);
    rows.push_back({check->data(Qt::UserRole), check->checkState() == Qt::Checked ? 1 : 0});
  }
  this->Status = QVariant::fromValue(rows);
  Q_EMIT this->openingStatusChanged();
}

void pqSHYXHoleFillOpeningTable::setAllChecks(bool checked)
{
  {
    QScopedValueRollback<bool> guard(this->Updating, true);
    for (int r = 0; r < this->Table->rowCount(); ++r)
    {
      this->Table->item(r, 0)->setCheckState(checked ? Qt::Checked : Qt::Unchecked);
    }
  }
  this->writeChecks();
}

void pqSHYXHoleFillOpeningTable::alignCameraToOpening(const QString& name)
{
    const QString data = this->metadata();
    if (data.isEmpty()) { return; }
    double origin[3], normal[3], radius = 0.0, area = 0.0;
    int pointCount = 0;
    bool found = false;
    const QString prefix = name + QLatin1Char('\t');
    const auto lines = data.split(QLatin1Char('\n'));
    for (const QString& line : lines)
    {
        if (!line.startsWith(prefix))
        {
            continue;
        }
        std::istringstream values(line.mid(prefix.size()).toStdString());
        values.imbue(std::locale::classic());
        found = static_cast<bool>(values >> area >> pointCount >> origin[0] >> origin[1] >> origin[2]
            >> normal[0] >> normal[1] >> normal[2] >> radius);
        break;
    }
    if (!found || !std::isfinite(radius) || radius <= 0.0)
    {
        return;
    }
    for (int axis = 0; axis < 3; ++axis)
    {
        if (!std::isfinite(origin[axis]) || !std::isfinite(normal[axis]))
        {
            return;
        }
    }
    auto* renderView = qobject_cast<pqRenderView*>(this->view());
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
    double position[3], focal[3], up[3];
    vtkSMPropertyHelper(viewProxy, "CameraPosition").Get(position, 3);
    vtkSMPropertyHelper(viewProxy, "CameraFocalPoint").Get(focal, 3);
    vtkSMPropertyHelper(viewProxy, "CameraViewUp").Get(up, 3);
    if (vtkMath::Normalize(normal) < 1e-15)
    {
        // Degenerate or inconsistently wound patches retain the current viewing direction.
        for (int axis = 0; axis < 3; ++axis)
        {
            normal[axis] = position[axis] - focal[axis];
        }
        if (vtkMath::Normalize(normal) < 1e-15)
        {
            normal[2] = 1.0;
        }
    }

    constexpr double openingFill = 0.6;
    double viewAngle = viewProxy->GetProperty("CameraViewAngle")
        ? vtkSMPropertyHelper(viewProxy, "CameraViewAngle").GetAsDouble() : 30.0;
    if (!(viewAngle > 1.0 && viewAngle < 179.0))
    {
        viewAngle = 30.0;
    }
    QWidget* viewport = renderView->widget();
    const double aspect = viewport
        ? static_cast<double>(std::max(1, viewport->width())) / std::max(1, viewport->height())
        : 1.0;
    const double tanVertical = std::tan(vtkMath::RadiansFromDegrees(viewAngle) * 0.5);
    const double distance = radius /
        (openingFill * std::max(1e-4, std::min(tanVertical, tanVertical * aspect)));
    if (viewProxy->GetProperty("CameraParallelProjection") &&
        vtkSMPropertyHelper(viewProxy, "CameraParallelProjection").GetAsInt() &&
        viewProxy->GetProperty("CameraParallelScale"))
    {
        vtkSMPropertyHelper(viewProxy, "CameraParallelScale").Set(
            radius / (openingFill * std::max(std::min(1.0, aspect), 1e-4)));
    }
    for (int axis = 0; axis < 3; ++axis)
    {
        position[axis] = origin[axis] + distance * normal[axis];
    }
    if (vtkMath::Normalize(up) < 1e-15 || std::fabs(vtkMath::Dot(up, normal)) > 0.99)
    {
        up[0] = 0.0;
        up[1] = std::fabs(normal[2]) > 0.9 ? 1.0 : 0.0;
        up[2] = std::fabs(normal[2]) > 0.9 ? 0.0 : 1.0;
    }
    const double along = vtkMath::Dot(up, normal);
    for (int axis = 0; axis < 3; ++axis)
    {
        up[axis] -= along * normal[axis];
    }
    vtkMath::Normalize(up);
    vtkSMPropertyHelper(viewProxy, "CameraFocalPoint").Set(origin, 3);
    vtkSMPropertyHelper(viewProxy, "CameraPosition").Set(position, 3);
    vtkSMPropertyHelper(viewProxy, "CameraViewUp").Set(up, 3);
    viewProxy->UpdateVTKObjects();
    renderView->setCenterOfRotation(origin);
    renderView->render();
}

