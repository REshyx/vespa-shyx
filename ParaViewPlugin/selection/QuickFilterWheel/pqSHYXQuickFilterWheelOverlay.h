#ifndef pqSHYXQuickFilterWheelOverlay_h
#define pqSHYXQuickFilterWheelOverlay_h

#include <QPoint>
#include <QStringList>
#include <QVector>
#include <QWidget>

/**
 * Transparent, input-transparent ring drawn around the cursor by
 * pqSHYXQuickFilterWheel.
 *
 * The widget is a top-level Qt::Tool window flagged WindowTransparentForInput,
 * so the 3D view keeps receiving every mouse event; the controller only asks
 * sectorAt() for the sector under the cursor. Nothing here handles events.
 *
 * Layout: sector 0's leading edge is fixed at 9 o'clock and the sectors run
 * clockwise from there, so the first slot stays put as the count changes.
 * Labels are drawn tangentially, which keeps them inside the ring for any item
 * count.
 *
 * The special sector gets a distinct accent fill and its label is drawn upright
 * and larger. The Last-recent sector (the first one, when present) gets an
 * amber fill and a "(last recent)" caption under the filter name.
 *
 * The center hole is the cancel target and shows "esc".
 */
class pqSHYXQuickFilterWheelOverlay : public QWidget
{
  Q_OBJECT
  typedef QWidget Superclass;

public:
  explicit pqSHYXQuickFilterWheelOverlay(QWidget* parent = nullptr);
  ~pqSHYXQuickFilterWheelOverlay() override;

  /// Labels and per-item enabled flags. The item count defines the sector count.
  /// \a specialIndex (or -1) marks the "+" configure sector.
  /// \a recentIndex (or -1) marks the Last-recent sector.
  void setItems(const QStringList& labels, const QVector<bool>& enabled, int specialIndex = -1,
    int recentIndex = -1);

  /// -1 = no sector highlighted.
  void setHovered(int index);
  int hovered() const { return this->Hovered; }

  /// Sector index under \a globalPosition, or -1 in the center hole / outside.
  int sectorAt(const QPoint& globalPosition) const;

  /// True inside the outer radius (the center hole counts: it cancels).
  bool containsPoint(const QPoint& globalPosition) const;

  /// Center the wheel on \a globalPosition (clamped to the screen) and show it.
  void showAtGlobal(const QPoint& globalPosition);

  /// Outer ring radius in logical pixels.
  static int outerRadius();
  /// Widget width/height in logical pixels.
  static int widgetSize();

protected:
  void paintEvent(QPaintEvent* event) override;

private:
  Q_DISABLE_COPY(pqSHYXQuickFilterWheelOverlay)

  QStringList Labels;
  QVector<bool> Enabled;
  int SpecialIndex = -1;
  int RecentIndex = -1;
  /// Polar angle (degrees, counter-clockwise from 3 o'clock) where sector 0's
  /// leading edge sits. 180 degrees is 9 o'clock; sectors run clockwise.
  qreal StartAngle = 180.0;
  int Hovered = -1;
  QPoint Center;
};

#endif
