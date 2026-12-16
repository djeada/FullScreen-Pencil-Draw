/**
 * @file layer_panel.cpp
 * @brief Implementation of the layer panel widget.
 */
#include "layer_panel.h"
#include "../core/action.h"
#include "../core/app_constants.h"
#include "../core/item_store.h"
#include "../core/layer.h"
#include "../core/scene_controller.h"
#include "../core/theme_manager.h"
#include "animated_button.h"
#include "architecture_elements.h"
#include "brush_stroke_item.h"
#include "canvas.h"
#include "electronics_elements.h"
#include "item_painting.h"
#include "latex_text_item.h"
#include "mermaid_text_item.h"
#include "raster_layer_item.h"
#include "text_on_path_item.h"
#include "wire_item.h"
#include <QDropEvent>
#include <QFormLayout>
#include <QGraphicsEllipseItem>
#include <QGraphicsItemGroup>
#include <QGraphicsLineItem>
#include <QGraphicsPathItem>
#include <QGraphicsPixmapItem>
#include <QGraphicsPolygonItem>
#include <QGraphicsRectItem>
#include <QGraphicsTextItem>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHash>
#include <QHeaderView>
#include <QIcon>
#include <QImage>
#include <QInputDialog>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QScrollArea>
#include <QScrollBar>
#include <QShortcut>
#include <QTimer>
#include <QVBoxLayout>
#include <cmath>

static void applyLayerButtonIcon(QPushButton *button, const QString &iconPath,
                                 const QString &fallbackText) {
  const QIcon icon(iconPath);
  if (icon.isNull()) {
    button->setText(fallbackText);
    return;
  }
  button->setText(QString());
  button->setIcon(icon);
  button->setIconSize(QSize(18, 18));
  // Remembered so applyTheme() can re-tint the icon for the active theme.
  button->setProperty("layerIconPath", iconPath);
}

// The bundled SVGs use a fixed light stroke that disappears on the light
// theme; recolour them (checked buttons sit on the orange accent: white).
static QIcon tintedLayerIcon(const QString &iconPath, const QColor &color) {
  const QIcon source(iconPath);
  if (source.isNull()) {
    return QIcon();
  }
  auto tinted = [&source](const QColor &tint) {
    QPixmap pm = source.pixmap(QSize(36, 36));
    QPainter painter(&pm);
    painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
    painter.fillRect(pm.rect(), tint);
    return pm;
  };
  QIcon icon;
  icon.addPixmap(tinted(color), QIcon::Normal, QIcon::Off);
  icon.addPixmap(tinted(Qt::white), QIcon::Normal, QIcon::On);
  return icon;
}

// LayerTreeWidget implementation
LayerTreeWidget::LayerTreeWidget(QWidget *parent) : QTreeWidget(parent) {}

void LayerTreeWidget::drawBranches(QPainter *painter, const QRect &rect,
                                   const QModelIndex &) const {
  // The indent beside an object stays plain: the style would otherwise paint
  // a detached block of the selection colour there.
  painter->fillRect(rect, palette().color(QPalette::Base));
}

namespace {
constexpr int kObjectNumberKey = 0x4c594e; // "LYN"
constexpr int kMaxThumbnails = 300;        // keep large drawings responsive
const QSize kThumbnailSize(28, 20);

// Shapes are drawn as outlines with a fixed pen width: scaled down with their
// own pens they would be too thin to see. Everything else paints itself.
void paintThumbnail(QPainter &painter, QGraphicsItem *item,
                    const QTransform &view, qreal penWidth) {
  if (dynamic_cast<QGraphicsItemGroup *>(item)) {
    for (QGraphicsItem *child : item->childItems())
      paintThumbnail(painter, child, view, penWidth);
    return;
  }
  QPainterPath outline;
  QPen pen;
  QBrush brush(Qt::NoBrush);
  if (auto *line = dynamic_cast<QGraphicsLineItem *>(item)) {
    outline.moveTo(line->line().p1());
    outline.lineTo(line->line().p2());
    pen = line->pen();
  } else if (auto *shape = dynamic_cast<QAbstractGraphicsShapeItem *>(item)) {
    if (auto *rect = dynamic_cast<QGraphicsRectItem *>(item))
      outline.addRect(rect->rect());
    else if (auto *ellipse = dynamic_cast<QGraphicsEllipseItem *>(item))
      outline.addEllipse(ellipse->rect());
    else if (auto *path = dynamic_cast<QGraphicsPathItem *>(item))
      outline = path->path();
    else if (auto *polygon = dynamic_cast<QGraphicsPolygonItem *>(item)) {
      outline.addPolygon(polygon->polygon());
      outline.closeSubpath();
    }
    pen = shape->pen();
    brush = shape->brush();
  }
  if (outline.isEmpty()) {
    paintItemTree(&painter, item, view, false);
    return;
  }
  QColor color = pen.style() == Qt::NoPen ? brush.color() : pen.color();
  color.setAlpha(qMax(color.alpha(), 160));
  painter.save();
  painter.setPen(QPen(color, penWidth));
  painter.setBrush(brush);
  painter.drawPath((item->sceneTransform() * view).map(outline));
  painter.restore();
}
} // namespace

void LayerTreeWidget::dropEvent(QDropEvent *event) {
  if (!layerManager_) {
    QTreeWidget::dropEvent(event);
    return;
  }

  const DropIndicatorPosition position = dropIndicatorPosition();
  QTreeWidgetItem *target = itemAt(event->position().toPoint());
  QTreeWidgetItem *source = currentItem();
  // Report "nothing moved" to Qt: the tree is rebuilt from the layer manager,
  // and after a MoveAction startDrag() would delete the selected rows.
  event->setDropAction(Qt::IgnoreAction);
  event->accept();
  QDragLeaveEvent leave;
  QTreeWidget::dragLeaveEvent(&leave); // clears the drop indicator
  if (event->source() != this || !source)
    return;

  if (source->data(0, LayerPanel::IsLayerRole).toBool())
    dropLayer(source, target, position);
  else if (target)
    dropItems(target, position);
}

void LayerTreeWidget::dropLayer(QTreeWidgetItem *source,
                                QTreeWidgetItem *target,
                                DropIndicatorPosition position) {
  const int count = topLevelItemCount();
  const int from = indexOfTopLevelItem(source);
  // Insertion point among the top-level rows (0 = above the top layer).
  int at = count;
  if (target) {
    QTreeWidgetItem *layerRow = target->parent() ? target->parent() : target;
    const int row = indexOfTopLevelItem(layerRow);
    if (target == layerRow && position == AboveItem)
      at = row;
    else if (target == layerRow && position == BelowItem)
      at = row + 1;
    else // onto a layer or one of its objects: take that layer's place
      at = row > from ? row + 1 : row;
  }
  if (at > from)
    --at;
  if (from < 0 || at == from)
    return;
  // The tree lists the top of the stack first.
  emit layerDropped(QUuid(source->data(0, LayerPanel::LayerIdRole).toString()),
                    count - 1 - at);
}

void LayerTreeWidget::dropItems(QTreeWidgetItem *target,
                                DropIndicatorPosition position) {
  // Selected objects, bottom of the stack first.
  QList<ItemId> ids;
  for (int i = topLevelItemCount() - 1; i >= 0; --i) {
    QTreeWidgetItem *layerRow = topLevelItem(i);
    for (int j = layerRow->childCount() - 1; j >= 0; --j) {
      if (layerRow->child(j)->isSelected())
        ids.append(ItemId::fromString(
            layerRow->child(j)->data(0, LayerPanel::ItemIdRole).toString()));
    }
  }
  if (ids.isEmpty())
    return;

  QUuid layerId(target->data(0, LayerPanel::LayerIdRole).toString());
  Layer *layer = layerManager_->layer(layerId);
  int index = 0;
  if (target->data(0, LayerPanel::IsLayerRole).toBool()) {
    const int row = indexOfTopLevelItem(target);
    if (position == AboveItem && row > 0) {
      // The gap above a layer header is the bottom of the layer above it.
      layerId = QUuid(
          topLevelItem(row - 1)->data(0, LayerPanel::LayerIdRole).toString());
      layer = layerManager_->layer(layerId);
    } else {
      index = layer ? layer->itemCount() : 0;
    }
  } else {
    index = target->data(0, LayerPanel::ItemIndexRole).toInt();
    if (position != BelowItem)
      ++index; // above the target row = higher in the stack
  }
  if (!layer)
    return;
  int shift = 0;
  for (const ItemId &id : ids) {
    const int at = layer->indexOfItem(id);
    if (at >= 0 && at < index)
      ++shift;
  }
  emit itemsDropped(ids, layerId, index - shift);
}

LayerPanel::LayerPanel(LayerManager *manager, QWidget *parent)
    : QDockWidget("Layers", parent), layerManager_(manager),
      itemStore_(nullptr), canvas_(nullptr), updatingSelection_(false) {
  setupUI();
  refreshLayerList();

  connect(layerTree_, &LayerTreeWidget::itemsDropped, this,
          &LayerPanel::onItemsDropped);
  connect(layerTree_, &LayerTreeWidget::layerDropped, this,
          &LayerPanel::onLayerDropped);

  // Connect layer manager signals
  if (layerManager_) {
    connect(layerManager_, &LayerManager::layerAdded, this,
            &LayerPanel::refreshLayerList);
    connect(layerManager_, &LayerManager::layerRemoved, this,
            &LayerPanel::refreshLayerList);
    connect(layerManager_, &LayerManager::layerOrderChanged, this,
            &LayerPanel::refreshLayerList);
    connect(layerManager_, &LayerManager::activeLayerChanged, this,
            &LayerPanel::refreshLayerList);
    connect(layerManager_, &LayerManager::itemOrderChanged, this,
            &LayerPanel::refreshLayerList);
    // Items added, removed or regrouped, including by undo/redo.
    connect(layerManager_, &LayerManager::layerContentsChanged, this,
            &LayerPanel::refreshLayerList);
  }

  connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
          [this]() { applyTheme(); });
}

LayerPanel::~LayerPanel() = default;

void LayerPanel::setCanvas(Canvas *canvas) {
  if (canvas_) {
    disconnect(canvas_, nullptr, this, nullptr);
    if (canvas_->scene())
      disconnect(canvas_->scene(), nullptr, this, nullptr);
  }

  canvas_ = canvas;
  if (!canvas_)
    return;
  if (canvas_->scene()) {
    connect(canvas_->scene(), &QGraphicsScene::selectionChanged, this,
            &LayerPanel::onCanvasSelectionChanged);
  }
  // Text rows show their contents: update them after edits, without
  // rebuilding the tree (which would disturb a click or drag in progress).
  connect(canvas_, &Canvas::canvasModified, this, [this]() {
    if (labelRefreshPending_)
      return;
    labelRefreshPending_ = true;
    QTimer::singleShot(0, this, &LayerPanel::refreshItemLabels);
  });
}

void LayerPanel::setItemStore(ItemStore *store) { itemStore_ = store; }

void LayerPanel::refreshItemLabels() {
  labelRefreshPending_ = false;
  if (!itemStore_)
    return;
  const bool wasBlocked = layerTree_->blockSignals(true);
  for (int i = 0; i < layerTree_->topLevelItemCount(); ++i) {
    QTreeWidgetItem *layerItem = layerTree_->topLevelItem(i);
    for (int j = 0; j < layerItem->childCount(); ++j) {
      QTreeWidgetItem *child = layerItem->child(j);
      const ItemId id =
          ItemId::fromString(child->data(0, ItemIdRole).toString());
      if (itemStore_->item(id)) {
        child->setText(0, itemDescription(id));
        child->setIcon(0, itemThumbnail(id));
      }
    }
  }
  layerTree_->blockSignals(wasBlocked);
}

void LayerPanel::showStatus(const QString &message) {
  if (canvas_)
    emit canvas_->statusMessage(message);
}

void LayerPanel::setupUI() {
  QWidget *container = new QWidget(this);
  QVBoxLayout *mainLayout = new QVBoxLayout(container);
  mainLayout->setContentsMargins(8, 8, 8, 8);
  mainLayout->setSpacing(8);

  // Layer tree
  layerTree_ = new LayerTreeWidget(container);
  layerTree_->setLayerManager(layerManager_);
  layerTree_->setHeaderHidden(true);
  layerTree_->setColumnCount(1);
  layerTree_->setSelectionMode(QAbstractItemView::ExtendedSelection);
  layerTree_->setDragDropMode(QAbstractItemView::InternalMove);
  layerTree_->setDefaultDropAction(Qt::MoveAction);
  layerTree_->setDragEnabled(true);
  layerTree_->setAcceptDrops(true);
  layerTree_->setDropIndicatorShown(true);
  layerTree_->setExpandsOnDoubleClick(false);
  layerTree_->setIndentation(16);
  layerTree_->setIconSize(kThumbnailSize);
  // The tree is what grows with the dock (it used to be capped while an
  // empty stretch below the controls took the space, so tall docks still
  // showed only a few rows); a minimum keeps several rows visible.
  layerTree_->setMinimumHeight(160);
  layerTree_->setContextMenuPolicy(Qt::CustomContextMenu);
  connect(layerTree_, &QTreeWidget::itemSelectionChanged, this,
          &LayerPanel::onTreeSelectionChanged);
  connect(layerTree_, &QWidget::customContextMenuRequested, this,
          &LayerPanel::onLayerTreeContextMenuRequested);
  connect(layerTree_, &QTreeWidget::itemDoubleClicked, this,
          [this](QTreeWidgetItem *row) {
            if (!row || !row->data(0, IsLayerRole).toBool())
              return;
            layerManager_->setActiveLayer(
                QUuid(row->data(0, LayerIdRole).toString()));
            onRenameLayer();
          });
  auto *renameShortcut = new QShortcut(QKeySequence(Qt::Key_F2), layerTree_);
  renameShortcut->setContext(Qt::WidgetShortcut);
  connect(renameShortcut, &QShortcut::activated, this,
          &LayerPanel::onRenameLayer);
  mainLayout->addWidget(layerTree_, 1);

  // Layer controls: two rows of five, leaving the height to the list.
  auto *controls = new QGridLayout();
  controls->setSpacing(4);
  controls->setAlignment(Qt::AlignHCenter);

  addButton_ = new AnimatedPushButton("", container);
  addButton_->setToolTip("Add new layer");
  applyLayerButtonIcon(addButton_, ":/ui-icons/layer_add.svg", "+");
  addButton_->setFixedSize(40, 40);
  static_cast<AnimatedPushButton *>(addButton_)
      ->setVariant(AnimatedButtonBase::Variant::Compact);
  connect(addButton_, &QPushButton::clicked, this, &LayerPanel::onAddLayer);
  controls->addWidget(addButton_, 0, 0);

  deleteButton_ = new AnimatedPushButton("", container);
  deleteButton_->setToolTip("Delete layer");
  applyLayerButtonIcon(deleteButton_, ":/ui-icons/layer_delete.svg", "-");
  deleteButton_->setFixedSize(40, 40);
  static_cast<AnimatedPushButton *>(deleteButton_)
      ->setVariant(AnimatedButtonBase::Variant::Compact);
  connect(deleteButton_, &QPushButton::clicked, this,
          &LayerPanel::onDeleteLayer);
  controls->addWidget(deleteButton_, 0, 1);

  duplicateButton_ = new AnimatedPushButton("", container);
  duplicateButton_->setToolTip("Duplicate layer");
  applyLayerButtonIcon(duplicateButton_, ":/ui-icons/layer_duplicate.svg", "D");
  duplicateButton_->setFixedSize(40, 40);
  static_cast<AnimatedPushButton *>(duplicateButton_)
      ->setVariant(AnimatedButtonBase::Variant::Compact);
  connect(duplicateButton_, &QPushButton::clicked, this,
          &LayerPanel::onDuplicateLayer);
  controls->addWidget(duplicateButton_, 0, 2);

  mergeButton_ = new AnimatedPushButton("", container);
  mergeButton_->setToolTip("Merge with layer below");
  applyLayerButtonIcon(mergeButton_, ":/ui-icons/layer_merge_down.svg", "M");
  mergeButton_->setFixedSize(40, 40);
  static_cast<AnimatedPushButton *>(mergeButton_)
      ->setVariant(AnimatedButtonBase::Variant::Compact);
  connect(mergeButton_, &QPushButton::clicked, this, &LayerPanel::onMergeDown);
  controls->addWidget(mergeButton_, 0, 3);

  moveUpButton_ = new AnimatedPushButton("", container);
  moveUpButton_->setToolTip("Move layer up");
  applyLayerButtonIcon(moveUpButton_, ":/ui-icons/layer_move_up.svg", "U");
  moveUpButton_->setFixedSize(40, 40);
  static_cast<AnimatedPushButton *>(moveUpButton_)
      ->setVariant(AnimatedButtonBase::Variant::Compact);
  connect(moveUpButton_, &QPushButton::clicked, this,
          &LayerPanel::onMoveLayerUp);
  controls->addWidget(moveUpButton_, 1, 0);

  moveDownButton_ = new AnimatedPushButton("", container);
  moveDownButton_->setToolTip("Move layer down");
  applyLayerButtonIcon(moveDownButton_, ":/ui-icons/layer_move_down.svg", "D");
  moveDownButton_->setFixedSize(40, 40);
  static_cast<AnimatedPushButton *>(moveDownButton_)
      ->setVariant(AnimatedButtonBase::Variant::Compact);
  connect(moveDownButton_, &QPushButton::clicked, this,
          &LayerPanel::onMoveLayerDown);
  controls->addWidget(moveDownButton_, 1, 1);

  visibilityButton_ = new AnimatedPushButton("", container);
  visibilityButton_->setToolTip("Toggle visibility");
  applyLayerButtonIcon(visibilityButton_, ":/ui-icons/layer_visibility.svg",
                       "V");
  visibilityButton_->setFixedSize(40, 40);
  visibilityButton_->setCheckable(true);
  static_cast<AnimatedPushButton *>(visibilityButton_)
      ->setVariant(AnimatedButtonBase::Variant::Compact);
  connect(visibilityButton_, &QPushButton::clicked, this,
          &LayerPanel::onVisibilityToggled);
  controls->addWidget(visibilityButton_, 1, 2);

  lockButton_ = new AnimatedPushButton("", container);
  lockButton_->setToolTip("Toggle lock");
  applyLayerButtonIcon(lockButton_, ":/ui-icons/layer_lock.svg", "L");
  lockButton_->setFixedSize(40, 40);
  lockButton_->setCheckable(true);
  static_cast<AnimatedPushButton *>(lockButton_)
      ->setVariant(AnimatedButtonBase::Variant::Compact);
  connect(lockButton_, &QPushButton::clicked, this, &LayerPanel::onLockToggled);
  controls->addWidget(lockButton_, 1, 3);

  mergeItemsButton_ = new AnimatedPushButton("Grp", container);
  mergeItemsButton_->setToolTip("Group the selected objects");
  applyLayerButtonIcon(mergeItemsButton_, ":/ui-icons/layer_group.svg", "G");
  mergeItemsButton_->setFixedSize(40, 40);
  static_cast<AnimatedPushButton *>(mergeItemsButton_)
      ->setVariant(AnimatedButtonBase::Variant::Compact);
  connect(mergeItemsButton_, &QPushButton::clicked, this,
          &LayerPanel::onMergeSelectedItems);
  controls->addWidget(mergeItemsButton_, 1, 4);

  flattenButton_ = new AnimatedPushButton("Flat", container);
  flattenButton_->setToolTip("Flatten all layers into one");
  applyLayerButtonIcon(flattenButton_, ":/ui-icons/layer_flatten.svg", "F");
  flattenButton_->setFixedSize(40, 40);
  static_cast<AnimatedPushButton *>(flattenButton_)
      ->setVariant(AnimatedButtonBase::Variant::Compact);
  connect(flattenButton_, &QPushButton::clicked, this,
          &LayerPanel::onFlattenAll);
  controls->addWidget(flattenButton_, 0, 4);

  mainLayout->addLayout(controls);

  // Opacity control
  auto *properties = new QFormLayout();
  properties->setContentsMargins(0, 0, 0, 0);
  properties->setSpacing(6);
  auto *opacityLayout = new QHBoxLayout();

  opacitySlider_ = new QSlider(Qt::Horizontal, container);
  opacitySlider_->setRange(0, 100);
  opacitySlider_->setValue(100);
  opacitySlider_->setMinimumHeight(24);
  connect(opacitySlider_, &QSlider::valueChanged, this,
          &LayerPanel::onOpacityChanged);
  connect(opacitySlider_, &QSlider::sliderPressed, this, [this]() {
    if (Layer *layer = layerManager_->activeLayer()) {
      opacityDragLayer_ = layer->id();
      opacityDragStart_ = layer->opacity();
    }
  });
  connect(opacitySlider_, &QSlider::sliderReleased, this, [this]() {
    if (Layer *layer = layerManager_->layer(opacityDragLayer_))
      recordOpacityChange(opacityDragLayer_, opacityDragStart_,
                          layer->opacity());
    opacityDragLayer_ = QUuid();
  });
  opacitySlider_->setFocusPolicy(Qt::StrongFocus);
  opacitySlider_->installEventFilter(this);
  opacityLayout->addWidget(opacitySlider_);

  opacityLabel_ = new QLabel("100%", container);
  opacityLabel_->setMinimumWidth(36);
  opacityLayout->addWidget(opacityLabel_);

  properties->addRow(tr("Opacity"), opacityLayout);

  // Blend mode control
  blendModeCombo_ = new QComboBox(container);
  blendModeCombo_->addItem("Normal",
                           static_cast<int>(Layer::BlendMode::Normal));
  blendModeCombo_->addItem("Multiply",
                           static_cast<int>(Layer::BlendMode::Multiply));
  blendModeCombo_->addItem("Screen",
                           static_cast<int>(Layer::BlendMode::Screen));
  blendModeCombo_->addItem("Overlay",
                           static_cast<int>(Layer::BlendMode::Overlay));
  blendModeCombo_->addItem("Darken",
                           static_cast<int>(Layer::BlendMode::Darken));
  blendModeCombo_->addItem("Lighten",
                           static_cast<int>(Layer::BlendMode::Lighten));
  blendModeCombo_->addItem("Color Dodge",
                           static_cast<int>(Layer::BlendMode::ColorDodge));
  blendModeCombo_->addItem("Color Burn",
                           static_cast<int>(Layer::BlendMode::ColorBurn));
  blendModeCombo_->addItem("Hard Light",
                           static_cast<int>(Layer::BlendMode::HardLight));
  blendModeCombo_->addItem("Soft Light",
                           static_cast<int>(Layer::BlendMode::SoftLight));
  blendModeCombo_->addItem("Difference",
                           static_cast<int>(Layer::BlendMode::Difference));
  blendModeCombo_->addItem("Exclusion",
                           static_cast<int>(Layer::BlendMode::Exclusion));
  blendModeCombo_->setMinimumHeight(28);
  blendModeCombo_->setFocusPolicy(Qt::StrongFocus);
  blendModeCombo_->installEventFilter(this);
  connect(blendModeCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged),
          this, &LayerPanel::onBlendModeChanged);
  properties->addRow(tr("Blend"), blendModeCombo_);
  mainLayout->addLayout(properties);

  container->setLayout(mainLayout);

  // The panel's contents (tree + buttons + opacity + blend controls) can be
  // taller than the dock on small screens; wrap them in a scroll area so
  // nothing becomes unreachable.
  auto *scrollArea = new QScrollArea(this);
  scrollArea->setWidget(container);
  scrollArea->setWidgetResizable(true);
  scrollArea->setFrameShape(QFrame::NoFrame);
  scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  scrollArea->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  setWidget(scrollArea);
  setMinimumWidth(240);
  setMaximumWidth(280);
  applyTheme();
}

void LayerPanel::applyTheme() {
  const bool darkTheme = ThemeManager::instance().isDarkTheme();

  const QColor iconColor = darkTheme ? QColor("#DDE3F0") : QColor("#3f3f46");
  for (QPushButton *button : findChildren<QPushButton *>()) {
    const QString iconPath = button->property("layerIconPath").toString();
    if (!iconPath.isEmpty()) {
      button->setIcon(tintedLayerIcon(iconPath, iconColor));
    }
  }

  if (darkTheme) {
    setStyleSheet(R"(
      QDockWidget {
        background-color: #10161d;
        color: #fff7ed;
        font-weight: 500;
      }
      QDockWidget::title {
        background: qlineargradient(x1:0, y1:0, x2:1, y2:0,
                                    stop:0 #17212b, stop:0.55 #121922, stop:1 #10161d);
        padding: 12px 14px;
        font-weight: 700;
        letter-spacing: 0.6px;
        border-bottom: 1px solid rgba(255, 244, 230, 0.08);
      }
      QTreeWidget {
        background-color: #131b23;
        color: #fff7ed;
        border: 1px solid rgba(255, 244, 230, 0.08);
        border-radius: 14px;
        padding: 8px;
        outline: none;
      }
      QTreeWidget::item {
        padding: 6px 8px;
        border-radius: 6px;
        margin: 1px;
      }
      QTreeWidget::item:hover {
        background-color: #1d2934;
      }
      QTreeWidget::item:selected {
        background-color: #f97316;
        color: #fffaf4;
      }
      QTreeWidget::branch, QTreeWidget::branch:selected {
        background: transparent;
      }
      QTreeWidget::branch:has-children:!has-siblings:closed,
      QTreeWidget::branch:closed:has-children:has-siblings,
      QTreeWidget::branch:open:has-children:!has-siblings,
      QTreeWidget::branch:open:has-children:has-siblings {
        image: none;
        border-image: none;
      }
      QPushButton {
        background-color: #17212b;
        color: #f4efe8;
        border: 1px solid rgba(255, 244, 230, 0.08);
        border-radius: 12px;
        padding: 0px;
        min-width: 38px;
        min-height: 38px;
        font-size: 13px;
        font-weight: 600;
      }
      QPushButton:hover {
        background-color: #1d2934;
        border: 1px solid rgba(249, 115, 22, 0.35);
        color: #fff7ed;
      }
      QPushButton:pressed {
        background-color: rgba(249, 115, 22, 0.14);
      }
      QPushButton:checked {
        background-color: #f97316;
        color: #fffaf4;
        border: 1px solid rgba(255, 244, 230, 0.28);
      }
      QPushButton:checked:hover {
        background-color: #fb923c;
      }
      QPushButton:disabled {
        background-color: rgba(255, 244, 230, 0.03);
        color: #675e57;
        border: 1px solid rgba(255, 244, 230, 0.04);
      }
      QGroupBox {
        color: #d0c4b7;
        border: 1px solid rgba(255, 244, 230, 0.08);
        border-radius: 14px;
        margin-top: 18px;
        padding-top: 14px;
        font-weight: 600;
      }
      QGroupBox::title {
        subcontrol-origin: margin;
        left: 12px;
        padding: 0 8px;
        color: #fff7ed;
      }
      QSlider::groove:horizontal {
        background: #1c2630;
        height: 8px;
        border-radius: 4px;
      }
      QSlider::handle:horizontal {
        background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                                    stop:0 #fdba74, stop:1 #f97316);
        width: 18px;
        height: 18px;
        margin: -5px 0;
        border-radius: 9px;
        border: 2px solid rgba(255, 244, 230, 0.15);
      }
      QSlider::handle:horizontal:hover {
        background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                                    stop:0 #fed7aa, stop:1 #fb923c);
      }
      QSlider::sub-page:horizontal {
        background: qlineargradient(x1:0, y1:0, x2:1, y2:0,
                                    stop:0 #f97316, stop:1 #fb923c);
        border-radius: 4px;
      }
      QLabel {
        color: #fff7ed;
      }
      QComboBox {
        background-color: #17212b;
        color: #f4efe8;
        border: 1px solid rgba(255, 244, 230, 0.08);
        border-radius: 10px;
        padding: 6px 10px;
        min-height: 22px;
        font-weight: 600;
      }
      QComboBox:hover {
        background-color: #1d2934;
        border: 1px solid rgba(249, 115, 22, 0.35);
      }
      QComboBox::drop-down {
        border: none;
        padding-right: 8px;
      }
      QComboBox::down-arrow {
        /* Qt style sheets cannot draw CSS border triangles (that showed
           a bar); use the arrow image. */
        image: url(:/ui-icons/arrow_down_dark.png);
        width: 10px;
        height: 6px;
      }
      QComboBox QAbstractItemView {
        background-color: #17212b;
        color: #f4efe8;
        border: 1px solid rgba(255, 244, 230, 0.1);
        selection-background-color: #f97316;
        selection-color: #fffaf4;
        outline: none;
      }
    )");
  } else {
    setStyleSheet(R"(
      QDockWidget {
        background-color: #f5efe6;
        color: #31261d;
        font-weight: 500;
      }
      QDockWidget::title {
        background: qlineargradient(x1:0, y1:0, x2:1, y2:0,
                                    stop:0 #fff9f1, stop:0.55 #f7efe5, stop:1 #efe4d5);
        color: #31261d;
        padding: 12px 14px;
        font-weight: 700;
        letter-spacing: 0.6px;
        border-bottom: 1px solid #ddcfbc;
      }
      QTreeWidget {
        background-color: #fff9f1;
        color: #31261d;
        border: 1px solid #ddcfbc;
        border-radius: 14px;
        padding: 8px;
        outline: none;
      }
      QTreeWidget::item {
        padding: 6px 8px;
        border-radius: 6px;
        margin: 1px;
      }
      QTreeWidget::item:hover {
        background-color: #fff4e7;
      }
      QTreeWidget::item:selected {
        background-color: #f97316;
        color: #fffaf4;
      }
      QTreeWidget::branch, QTreeWidget::branch:selected {
        background: transparent;
      }
      QTreeWidget::branch:has-children:!has-siblings:closed,
      QTreeWidget::branch:closed:has-children:has-siblings,
      QTreeWidget::branch:open:has-children:!has-siblings,
      QTreeWidget::branch:open:has-children:has-siblings {
        image: none;
        border-image: none;
      }
      QPushButton {
        background-color: #fff9f1;
        color: #31261d;
        border: 1px solid #ddcfbc;
        border-radius: 12px;
        padding: 0px;
        min-width: 38px;
        min-height: 38px;
        font-size: 13px;
        font-weight: 600;
      }
      QPushButton:hover {
        background-color: #fff4e7;
        border: 1px solid rgba(234, 88, 12, 0.28);
      }
      QPushButton:pressed {
        background-color: #f6dfca;
      }
      QPushButton:checked {
        background-color: #f97316;
        color: #fffaf4;
        border: 1px solid rgba(117, 59, 19, 0.15);
      }
      QPushButton:disabled {
        background-color: #f4ede4;
        color: #b7ab9f;
        border: 1px solid #eadfd1;
      }
      QGroupBox {
        color: #7a6858;
        border: 1px solid #ddcfbc;
        border-radius: 14px;
        margin-top: 18px;
        padding-top: 14px;
        font-weight: 600;
      }
      QGroupBox::title {
        subcontrol-origin: margin;
        left: 12px;
        padding: 0 8px;
        color: #31261d;
      }
      QSlider::groove:horizontal {
        background: #e4d6c7;
        height: 8px;
        border-radius: 4px;
      }
      QSlider::handle:horizontal {
        background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                                    stop:0 #fb923c, stop:1 #ea580c);
        width: 18px;
        height: 18px;
        margin: -5px 0;
        border-radius: 9px;
        border: 2px solid rgba(117, 59, 19, 0.15);
      }
      QSlider::handle:horizontal:hover {
        background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                                    stop:0 #fdba74, stop:1 #f97316);
      }
      QSlider::sub-page:horizontal {
        background: qlineargradient(x1:0, y1:0, x2:1, y2:0,
                                    stop:0 #f97316, stop:1 #fb923c);
        border-radius: 4px;
      }
      QLabel {
        color: #31261d;
      }
      QComboBox {
        background-color: #fff9f1;
        color: #31261d;
        border: 1px solid #ddcfbc;
        border-radius: 10px;
        padding: 6px 10px;
        min-height: 22px;
        font-weight: 600;
      }
      QComboBox:hover {
        border: 1px solid rgba(234, 88, 12, 0.28);
      }
      QComboBox::drop-down {
        border: none;
        padding-right: 8px;
      }
      QComboBox::down-arrow {
        /* Qt style sheets cannot draw CSS border triangles (that showed
           a bar); use the arrow image. */
        image: url(:/ui-icons/arrow_down_light.png);
        width: 10px;
        height: 6px;
      }
      QComboBox QAbstractItemView {
        background-color: #fffaf4;
        color: #31261d;
        border: 1px solid #ddcfbc;
        selection-background-color: #f97316;
        selection-color: #fffaf4;
        outline: none;
      }
    )");
  }
}

void LayerPanel::refreshLayerList() {
  if (!layerManager_)
    return;

  // Don't rebuild the tree during a selection interaction — it would
  // destroy the items the user is clicking/dragging.
  if (updatingSelection_)
    return;

  // Block signals to prevent infinite recursion
  layerTree_->blockSignals(true);
  const int scroll = layerTree_->verticalScrollBar()->value();

  // Remember which layers the user collapsed. Only layers with children can
  // be collapsed (Qt never reports a childless item as expanded).
  QSet<QUuid> collapsedLayers;
  for (int i = 0; i < layerTree_->topLevelItemCount(); ++i) {
    QTreeWidgetItem *item = layerTree_->topLevelItem(i);
    if (item->childCount() > 0 && !item->isExpanded()) {
      collapsedLayers.insert(QUuid(item->data(0, LayerIdRole).toString()));
    }
  }

  layerTree_->clear();

  assignObjectNumbers();
  int objectCount = 0;
  for (int i = 0; i < layerManager_->layerCount(); ++i)
    objectCount += layerManager_->layer(i)->itemCount();
  showThumbnails_ = objectCount <= kMaxThumbnails;

  // Add layers in reverse order (top layer first in tree)
  for (int i = layerManager_->layerCount() - 1; i >= 0; --i) {
    Layer *layer = layerManager_->layer(i);
    if (!layer)
      continue;

    QStringList statusTokens;
    statusTokens.append(layer->isVisible() ? "V" : "H");
    if (layer->isLocked()) {
      statusTokens.append("L");
    }
    const QString prefix = QString("[%1] ").arg(statusTokens.join("|"));

    QTreeWidgetItem *layerItem = new QTreeWidgetItem(layerTree_);
    const bool isActive = i == layerManager_->activeLayerIndex();
    const bool isRaster = layer->type() == Layer::Type::Raster;
    // The active layer (where new drawing goes) gets its own marker: the
    // row highlight follows the tree selection, which may be an object.
    layerItem->setText(0, (isActive ? QStringLiteral("\u25CF ") : QString()) +
                              prefix + layer->name() +
                              (isRaster ? tr(" (pixels)") : QString()));
    layerItem->setToolTip(
        0, tr("%1 layer%2\n[V] visible, [H] hidden, [L] locked")
                   .arg(isRaster ? tr("Raster (pixel)") : tr("Vector"),
                        isActive ? tr(" - active: new drawing goes here")
                                 : QString()) +
               tr("\nHigher in the list is in front. Drag to reorder."));
    if (isActive)
      layerItem->setBackground(0, QColor(249, 115, 22, 45));
    layerItem->setData(0, LayerIdRole, layer->id().toString());
    layerItem->setData(0, IsLayerRole, true);
    // Layers can be dragged to reorder them, and objects dropped on them.
    layerItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable |
                        Qt::ItemIsDragEnabled | Qt::ItemIsDropEnabled);

    // Add items in reverse order (top item first = last in itemIds)
    const QList<ItemId> &ids = layer->itemIds();
    for (int j = ids.size() - 1; j >= 0; --j) {
      QTreeWidgetItem *childItem = new QTreeWidgetItem(layerItem);
      childItem->setText(0, itemDescription(ids[j]));
      childItem->setIcon(0, itemThumbnail(ids[j]));
      childItem->setToolTip(0, childItem->text(0) +
                                   tr("\nHigher in the list is in front. "
                                      "Drag to reorder or to another layer."));
      childItem->setData(0, ItemIdRole, ids[j].toString());
      childItem->setData(0, LayerIdRole, layer->id().toString());
      childItem->setData(0, IsLayerRole, false);
      childItem->setData(0, ItemIndexRole, j);
      // Items can be dragged and selected
      childItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable |
                          Qt::ItemIsDragEnabled);
    }

    // Expand if was previously expanded, or expand by default
    // Keep the user's collapsed choice; everything else (including new or
    // previously empty layers) is expanded so freshly drawn items show up.
    if (!collapsedLayers.contains(layer->id())) {
      layerItem->setExpanded(true);
    }
  }

  // Highlight active layer
  int activeIndex = layerManager_->activeLayerIndex();
  if (activeIndex >= 0) {
    int treeIndex = layerManager_->layerCount() - 1 - activeIndex;
    if (treeIndex >= 0 && treeIndex < layerTree_->topLevelItemCount()) {
      QTreeWidgetItem *activeItem = layerTree_->topLevelItem(treeIndex);
      QFont boldFont = activeItem->font(0);
      boldFont.setBold(true);
      activeItem->setFont(0, boldFont);
    }
  }

  layerTree_->blockSignals(false);

  // The rows are new: show the canvas selection on them again.
  onCanvasSelectionChanged();
  // Rebuilding would otherwise jump back to the top of a long list.
  layerTree_->doItemsLayout();
  layerTree_->verticalScrollBar()->setValue(scroll);
  // ...but keep the selected object in view, e.g. after Bring to Front.
  const QList<QTreeWidgetItem *> selectedRows = layerTree_->selectedItems();
  if (!selectedRows.isEmpty())
    layerTree_->scrollToItem(selectedRows.first());

  updateButtonStates();
  updatePropertyControls();
}

void LayerPanel::onCanvasSelectionChanged() {
  if (updatingSelection_ || !canvas_ || !canvas_->scene() || !itemStore_)
    return;

  updatingSelection_ = true;
  layerTree_->blockSignals(true);

  // Clear tree selection
  layerTree_->clearSelection();

  // Build hash map of tree children keyed by ItemId string for O(1) lookup.
  QHash<QString, QTreeWidgetItem *> treeItemMap;
  for (int i = 0; i < layerTree_->topLevelItemCount(); ++i) {
    QTreeWidgetItem *layerItem = layerTree_->topLevelItem(i);
    for (int j = 0; j < layerItem->childCount(); ++j) {
      QTreeWidgetItem *child = layerItem->child(j);
      treeItemMap.insert(child->data(0, ItemIdRole).toString(), child);
    }
  }

  // Select matching tree items using O(1) lookup per selected canvas item.
  QTreeWidgetItem *lastMatch = nullptr;
  QList<QGraphicsItem *> selected = canvas_->scene()->selectedItems();
  for (QGraphicsItem *gItem : selected) {
    ItemId id = itemStore_->idForItem(gItem);
    if (!id.isValid())
      continue;
    QTreeWidgetItem *child = treeItemMap.value(id.toString());
    if (child) {
      child->setSelected(true);
      lastMatch = child;
    }
  }
  if (lastMatch) {
    // Keep keyboard actions in step with what is selected on the canvas.
    layerTree_->setCurrentItem(lastMatch, 0, QItemSelectionModel::NoUpdate);
    layerTree_->scrollToItem(lastMatch);
  }

  layerTree_->blockSignals(false);
  updatingSelection_ = false;
  // Group / Merge availability depends on how many items are selected.
  updateButtonStates();
}

void LayerPanel::updateButtonStates() {
  if (!layerManager_)
    return;

  int layerCount = layerManager_->layerCount();
  int activeIndex = layerManager_->activeLayerIndex();

  deleteButton_->setEnabled(layerCount > 1);
  moveUpButton_->setEnabled(activeIndex < layerCount - 1 && activeIndex >= 0);
  moveDownButton_->setEnabled(activeIndex > 0);
  mergeButton_->setEnabled(activeIndex > 0);
  duplicateButton_->setEnabled(activeIndex >= 0);
  flattenButton_->setEnabled(layerCount > 1);

  // Enable merge items button when 2+ child items are selected in the tree
  int selectedItemCount = 0;
  QList<QTreeWidgetItem *> selected = layerTree_->selectedItems();
  for (QTreeWidgetItem *sel : selected) {
    if (!sel->data(0, IsLayerRole).toBool()) {
      selectedItemCount++;
    }
  }
  mergeItemsButton_->setEnabled(selectedItemCount >= 2);
}

void LayerPanel::updatePropertyControls() {
  if (!layerManager_)
    return;

  Layer *layer = layerManager_->activeLayer();
  if (layer) {
    opacitySlider_->blockSignals(true);
    // Rounded: truncating showed 29% as 28% (0.29 * 100 < 29).
    opacitySlider_->setValue(qRound(layer->opacity() * 100));
    opacitySlider_->blockSignals(false);
    opacityLabel_->setText(QString("%1%").arg(qRound(layer->opacity() * 100)));

    blendModeCombo_->blockSignals(true);
    int modeIndex =
        blendModeCombo_->findData(static_cast<int>(layer->blendMode()));
    if (modeIndex >= 0) {
      blendModeCombo_->setCurrentIndex(modeIndex);
    }
    blendModeCombo_->blockSignals(false);

    visibilityButton_->setChecked(layer->isVisible());
    visibilityButton_->setToolTip(layer->isVisible() ? tr("Hide layer")
                                                     : tr("Show layer"));
    lockButton_->setChecked(layer->isLocked());
    lockButton_->setToolTip(layer->isLocked() ? tr("Unlock layer")
                                              : tr("Lock layer"));
  }
}

void LayerPanel::addRasterOrVectorLayer(const QString &name, bool raster) {
  const LayerStackState before = layerManager_->captureState();
  layerManager_->createLayer(name, raster ? Layer::Type::Raster
                                          : Layer::Type::Vector);
  // Draw on the layer the user just added.
  layerManager_->setActiveLayer(layerManager_->layerCount() - 1);
  recordLayerStructureChange(tr("Add Layer"), before);
  emit addLayerRequested();
}

void LayerPanel::onAddLayer() {
  if (layerManager_) {
    addRasterOrVectorLayer(
        QString("Layer %1").arg(layerManager_->layerCount() + 1), false);
  }
}

void LayerPanel::onAddRasterLayer() {
  if (layerManager_) {
    addRasterOrVectorLayer(
        QString("Raster %1").arg(layerManager_->layerCount() + 1), true);
  }
}

void LayerPanel::onDeleteLayer() {
  if (!layerManager_)
    return;

  if (layerManager_->layerCount() <= 1) {
    QMessageBox::warning(this, "Cannot Delete",
                         "Cannot delete the last remaining layer.");
    return;
  }

  Layer *layer = layerManager_->activeLayer();
  if (!layer)
    return;
  const QUuid layerId = layer->id();
  if (layer->itemCount() > 0) {
    QString text = tr("Layer '%1' contains %n object(s). Delete it anyway?",
                      nullptr, layer->itemCount())
                       .arg(layer->name());
    if (layer->isLocked())
      text.prepend(tr("This layer is locked.\n\n"));
    QMessageBox::StandardButton reply = QMessageBox::question(
        this, "Delete Layer", text, QMessageBox::Yes | QMessageBox::No,
        QMessageBox::No);
    if (reply != QMessageBox::Yes) {
      return;
    }
  }
  // The dialog ran an event loop: find the layer again.
  int index = -1;
  for (int i = 0; i < layerManager_->layerCount(); ++i)
    if (layerManager_->layer(i)->id() == layerId)
      index = i;
  const LayerStackState before = layerManager_->captureState();
  // Park the items so Undo can bring the whole layer back.
  if (!layerManager_->deleteLayer(index,
                                  /*keepItemsForUndo=*/canvas_ != nullptr))
    return;
  recordLayerStructureChange(tr("Delete Layer"), before);
  emit deleteLayerRequested();
}

// Index 0 is the bottom of the stack and the tree lists the top layer first,
// so "up" on screen means a higher index (LayerManager::moveLayerDown).
void LayerPanel::onMoveLayerUp() {
  if (layerManager_) {
    const LayerStackState before = layerManager_->captureState();
    if (layerManager_->moveLayerDown(layerManager_->activeLayerIndex()))
      recordLayerStructureChange(tr("Move Layer"), before);
  }
}

void LayerPanel::onMoveLayerDown() {
  if (layerManager_) {
    const LayerStackState before = layerManager_->captureState();
    if (layerManager_->moveLayerUp(layerManager_->activeLayerIndex()))
      recordLayerStructureChange(tr("Move Layer"), before);
  }
}

void LayerPanel::onDuplicateLayer() {
  if (layerManager_) {
    const LayerStackState before = layerManager_->captureState();
    if (Layer *copy =
            layerManager_->duplicateLayer(layerManager_->activeLayerIndex())) {
      // Work continues on the copy.
      layerManager_->setActiveLayer(copy->id());
      recordLayerStructureChange(tr("Duplicate Layer"), before);
    }
  }
}

void LayerPanel::onMergeDown() {
  if (!layerManager_)
    return;
  const int activeIndex = layerManager_->activeLayerIndex();
  Layer *source = layerManager_->layer(activeIndex);
  Layer *target = layerManager_->layer(activeIndex - 1);
  if (!source || !target)
    return;
  if (!source->isVisible() || !target->isVisible()) {
    // Merging would reveal hidden content (or hide visible content).
    QMessageBox::information(this, tr("Merge Down"),
                             tr("Show both layers before merging them."));
    return;
  }
  if (layerManager_->mergeDownNeedsPicture(activeIndex)) {
    QMessageBox box(
        QMessageBox::Question, tr("Merge Down"),
        tr("These layers differ in opacity or blend mode. To keep the drawing "
           "looking the same, they will be merged into a single picture: its "
           "shapes and text can no longer be edited separately."),
        QMessageBox::Cancel, this);
    QPushButton *merge =
        box.addButton(tr("Merge as Picture"), QMessageBox::AcceptRole);
    box.setDefaultButton(merge);
    box.exec();
    if (box.clickedButton() != merge)
      return;
  }
  const LayerStackState before = layerManager_->captureState();
  if (layerManager_->mergeDown(activeIndex))
    recordLayerStructureChange(tr("Merge Down"), before, combineMergedPixels());
}

std::vector<std::unique_ptr<Action>> LayerPanel::combineMergedPixels() {
  Layer *active = layerManager_->activeLayer();
  if (!canvas_ || !canvas_->itemStore() || !active)
    return {};
  return combineRasterItems(*active, *canvas_->itemStore());
}

void LayerPanel::recordLayerStructureChange(
    const QString &description, const LayerStackState &before,
    std::vector<std::unique_ptr<Action>> pixelEdits) {
  if (!canvas_ || !layerManager_)
    return;
  auto change = std::make_unique<LayerStackAction>(
      description, layerManager_, canvas_->itemStore(), before,
      layerManager_->captureState());
  if (pixelEdits.empty()) {
    canvas_->addAction(std::move(change));
  } else {
    auto composite = std::make_unique<CompositeAction>();
    for (auto &edit : pixelEdits)
      composite->addAction(std::move(edit));
    composite->addAction(std::move(change));
    canvas_->addAction(std::move(composite));
  }
  refreshLayerList();
}

void LayerPanel::recordLayerEdit(const QString &description, const QUuid &id,
                                 std::function<void(Layer &)> undo,
                                 std::function<void(Layer &)> redo) {
  if (!canvas_)
    return;
  QPointer<LayerManager> layers(layerManager_);
  QPointer<LayerPanel> panel(this);
  auto replay = [layers, panel, id](const std::function<void(Layer &)> &fn) {
    Layer *layer = layers ? layers->layer(id) : nullptr;
    if (!layer)
      return;
    fn(*layer);
    layers->notifyLayerChanged(layer);
    if (panel) {
      panel->refreshLayerList();
      if (panel->canvas_) // blend modes change no item
        panel->canvas_->viewport()->update();
    }
  };
  canvas_->addAction(std::make_unique<CallbackAction>(
      description, [replay, undo]() { replay(undo); },
      [replay, redo]() { replay(redo); }));
}

void LayerPanel::onItemsDropped(const QList<ItemId> &ids, const QUuid &layerId,
                                int index) {
  Layer *target = layerManager_ ? layerManager_->layer(layerId) : nullptr;
  if (!target)
    return;
  for (const ItemId &id : ids) {
    Layer *source = layerManager_->findLayerForItem(id);
    if (!source)
      continue;
    if (source->isLocked() || target->isLocked()) {
      showStatus(tr("Unlock the layer to move objects in or out of it."));
      return;
    }
    if (source != target && itemStore_ &&
        dynamic_cast<RasterLayerItem *>(itemStore_->item(id))) {
      showStatus(tr("Pixels stay on their layer; use Merge Down to combine "
                    "raster layers."));
      return;
    }
  }
  const LayerStackState before = layerManager_->captureState();
  if (!layerManager_->moveItemsToLayer(ids, layerId, index))
    return;
  layerManager_->setActiveLayer(layerId);
  recordLayerStructureChange(tr("Move Objects"), before);
}

void LayerPanel::onLayerDropped(const QUuid &layerId, int index) {
  if (!layerManager_)
    return;
  const LayerStackState before = layerManager_->captureState();
  for (int i = 0; i < layerManager_->layerCount(); ++i) {
    if (layerManager_->layer(i)->id() != layerId)
      continue;
    if (layerManager_->moveLayer(i, index))
      recordLayerStructureChange(tr("Move Layer"), before);
    return;
  }
}

void LayerPanel::onMergeSelectedItems() {
  if (!layerManager_)
    return;

  // Collect selected child items (non-layer items) from the tree
  QList<ItemId> selectedIds;
  QList<QTreeWidgetItem *> selected = layerTree_->selectedItems();
  for (QTreeWidgetItem *sel : selected) {
    if (sel->data(0, IsLayerRole).toBool())
      continue;
    ItemId id = ItemId::fromString(sel->data(0, ItemIdRole).toString());
    if (id.isValid()) {
      selectedIds.append(id);
    }
  }

  if (selectedIds.size() < 2) {
    QMessageBox::information(
        this, "Merge Items",
        "Select at least 2 items within a layer to merge.");
    return;
  }

  // Group through the canvas like "Merge Selected" in the context menu, so
  // the operation is undoable and keeps the children registered.
  if (canvas_ && canvas_->scene() && itemStore_) {
    canvas_->scene()->clearSelection();
    for (const ItemId &id : selectedIds) {
      if (QGraphicsItem *item = itemStore_->item(id))
        item->setSelected(true);
    }
    canvas_->groupSelectedItems();
    return;
  }

  ItemId groupId = layerManager_->mergeItems(selectedIds);
  if (!groupId.isValid()) {
    QMessageBox::warning(
        this, "Merge Items",
        "Could not merge items. Ensure all selected items are in the same "
        "layer.");
  }
}

void LayerPanel::onFlattenAll() {
  if (!layerManager_)
    return;

  if (layerManager_->layerCount() <= 1)
    return;

  int hidden = 0;
  for (int i = 0; i < layerManager_->layerCount(); ++i)
    if (Layer *layer = layerManager_->layer(i); layer && !layer->isVisible())
      ++hidden;
  QString text = tr("Merge all visible layers into a single layer?");
  if (hidden > 0)
    text += tr("\n\n%n hidden layer(s) are kept as they are.", nullptr, hidden);
  text += tr("\n\nLayer opacity and blend modes of the merged layers are "
             "replaced by the bottom layer's. You can undo this.");
  QMessageBox::StandardButton reply = QMessageBox::question(
      this, "Flatten All Layers", text, QMessageBox::Yes | QMessageBox::No,
      QMessageBox::No);
  if (reply != QMessageBox::Yes) {
    return;
  }

  const LayerStackState before = layerManager_->captureState();
  if (layerManager_->flattenAll())
    recordLayerStructureChange(tr("Flatten"), before, combineMergedPixels());
}

void LayerPanel::onTreeSelectionChanged() {
  if (!layerManager_ || updatingSelection_)
    return;

  QList<QTreeWidgetItem *> selected = layerTree_->selectedItems();
  if (selected.isEmpty())
    return;

  // Gather all data from tree items BEFORE triggering any signals that
  // could call refreshLayerList() and destroy the tree items.
  // The row just clicked decides the active layer (not the first selected).
  QTreeWidgetItem *current = layerTree_->currentItem();
  QTreeWidgetItem *lead =
      current && current->isSelected() ? current : selected.first();
  const bool isLayer = lead->data(0, IsLayerRole).toBool();
  const QUuid layerId(lead->data(0, LayerIdRole).toString());

  QList<ItemId> selectedItemIds;
  for (QTreeWidgetItem *sel : selected) {
    if (sel->data(0, IsLayerRole).toBool())
      continue;
    selectedItemIds.append(
        ItemId::fromString(sel->data(0, ItemIdRole).toString()));
  }

  // Now safe to trigger signals — tree items may be destroyed after this
  updatingSelection_ = true;
  layerManager_->setActiveLayer(layerId);

  if ((!isLayer || !selectedItemIds.isEmpty()) && canvas_ && canvas_->scene() &&
      itemStore_) {
    canvas_->scene()->clearSelection();
    for (const ItemId &id : selectedItemIds) {
      if (QGraphicsItem *gItem = itemStore_->item(id)) {
        gItem->setSelected(true);
      }
    }
  }

  if (isLayer) {
    emit layerSelected(layerManager_->activeLayerIndex());
  }
  updatingSelection_ = false;

  // refreshLayerList() was skipped while updatingSelection_ was set, so move
  // the active-layer highlight in place (rebuilding would drop the tree
  // selection the user just made).
  const int activeTreeIndex =
      layerManager_->layerCount() - 1 - layerManager_->activeLayerIndex();
  for (int i = 0; i < layerTree_->topLevelItemCount(); ++i) {
    QTreeWidgetItem *layerItem = layerTree_->topLevelItem(i);
    QFont font = layerItem->font(0);
    const bool isActive = i == activeTreeIndex;
    font.setBold(isActive);
    layerItem->setFont(0, font);

    // Keep the marker, tint and tooltip in step with the bold font, or the
    // "active" dot and highlight stay on the previous layer.
    const QString marker = QStringLiteral("\u25CF ");
    QString text = layerItem->text(0);
    if (text.startsWith(marker))
      text = text.mid(marker.size());
    layerItem->setText(0, (isActive ? marker : QString()) + text);
    layerItem->setBackground(0, isActive ? QBrush(QColor(249, 115, 22, 45))
                                         : QBrush());
    const QString activeNote = tr(" - active: new drawing goes here");
    QString tip = layerItem->toolTip(0);
    tip.remove(activeNote);
    if (isActive) {
      const int at = tip.indexOf(QLatin1Char('\n'));
      tip.insert(at < 0 ? tip.size() : at, activeNote);
    }
    layerItem->setToolTip(0, tip);
  }

  updateButtonStates();
  updatePropertyControls();
}

void LayerPanel::onOpacityChanged(int value) {
  if (layerManager_) {
    Layer *layer = layerManager_->activeLayer();
    if (layer) {
      const qreal previous = layer->opacity();
      layer->setOpacity(value / 100.0);
      opacityLabel_->setText(QString("%1%").arg(value));
      layerManager_->notifyLayerChanged(layer);
      // A drag is recorded once, on release; keys and clicks right away.
      if (!opacitySlider_->isSliderDown())
        recordOpacityChange(layer->id(), previous, layer->opacity());
    }
  }
}

void LayerPanel::recordOpacityChange(const QUuid &id, qreal from, qreal to) {
  if (qFuzzyCompare(1.0 + from, 1.0 + to))
    return;
  recordLayerEdit(
      tr("Layer Opacity"), id, [from](Layer &layer) { layer.setOpacity(from); },
      [to](Layer &layer) { layer.setOpacity(to); });
}

void LayerPanel::onBlendModeChanged(int index) {
  if (layerManager_) {
    Layer *layer = layerManager_->activeLayer();
    if (layer && index >= 0) {
      const Layer::BlendMode previous = layer->blendMode();
      auto mode = static_cast<Layer::BlendMode>(
          blendModeCombo_->itemData(index).toInt());
      if (mode == previous)
        return;
      layer->setBlendMode(mode);
      layerManager_->notifyLayerChanged(layer);
      if (canvas_) {
        canvas_->viewport()->update();
      }
      recordLayerEdit(
          tr("Blend Mode"), layer->id(),
          [previous](Layer &l) { l.setBlendMode(previous); },
          [mode](Layer &l) { l.setBlendMode(mode); });
    }
  }
}

bool LayerPanel::eventFilter(QObject *watched, QEvent *event) {
  // Scrolling the panel must not change opacity or blend mode just because
  // the pointer passes over their controls.
  if (event->type() == QEvent::Wheel &&
      (watched == opacitySlider_ || watched == blendModeCombo_) &&
      !static_cast<QWidget *>(watched)->hasFocus()) {
    event->ignore();
    return true;
  }
  return QDockWidget::eventFilter(watched, event);
}

void LayerPanel::onVisibilityToggled() {
  if (layerManager_) {
    Layer *layer = layerManager_->activeLayer();
    if (layer) {
      const bool visible = !layer->isVisible();
      layer->setVisible(visible);
      layerManager_->notifyLayerChanged(layer);
      visibilityButton_->setChecked(layer->isVisible());
      recordLayerEdit(
          visible ? tr("Show Layer") : tr("Hide Layer"), layer->id(),
          [visible](Layer &l) { l.setVisible(!visible); },
          [visible](Layer &l) { l.setVisible(visible); });
      refreshLayerList();
    }
  }
}

void LayerPanel::onLockToggled() {
  if (layerManager_) {
    Layer *layer = layerManager_->activeLayer();
    if (layer) {
      const bool locked = !layer->isLocked();
      layer->setLocked(locked);
      layerManager_->notifyLayerChanged(layer);
      lockButton_->setChecked(layer->isLocked());
      recordLayerEdit(
          locked ? tr("Lock Layer") : tr("Unlock Layer"), layer->id(),
          [locked](Layer &l) { l.setLocked(!locked); },
          [locked](Layer &l) { l.setLocked(locked); });
      refreshLayerList();
    }
  }
}

void LayerPanel::onLayerTreeContextMenuRequested(const QPoint &pos) {
  if (!layerManager_ || !layerTree_) {
    return;
  }

  QTreeWidgetItem *clickedItem = layerTree_->itemAt(pos);
  const QPoint globalPos = layerTree_->viewport()->mapToGlobal(pos);
  QMenu menu(this);

  if (!clickedItem) {
    QAction *addLayerAction = menu.addAction("Add Vector Layer");
    QAction *addRasterAction = menu.addAction("Add Raster (Pixel) Layer");
    QAction *chosen = menu.exec(globalPos);
    if (chosen == addLayerAction) {
      onAddLayer();
    } else if (chosen == addRasterAction) {
      onAddRasterLayer();
    }
    return;
  }

  // Match common UX: right-click selects the clicked row if it wasn't selected.
  if (!clickedItem->isSelected()) {
    layerTree_->clearSelection();
    clickedItem->setSelected(true);
    layerTree_->setCurrentItem(clickedItem);
  }

  const bool isLayer = clickedItem->data(0, IsLayerRole).toBool();
  const QUuid layerId(clickedItem->data(0, LayerIdRole).toString());

  if (isLayer) {
    Layer *layer = layerManager_->layer(layerId);
    if (!layer) {
      return;
    }
    int layerIndex = -1;
    for (int i = 0; i < layerManager_->layerCount(); ++i) {
      Layer *candidate = layerManager_->layer(i);
      if (candidate && candidate->id() == layerId) {
        layerIndex = i;
        break;
      }
    }

    const int layerCount = layerManager_->layerCount();

    QAction *addLayerAction = menu.addAction("Add Layer");
    menu.addSeparator();
    QAction *renameLayerAction = menu.addAction("Rename Layer...");
    QAction *resizeLayerAction = menu.addAction(tr("Resize Layer Contents..."));
    QAction *duplicateLayerAction = menu.addAction("Duplicate Layer");
    QAction *mergeDownAction = menu.addAction("Merge Down");
    QAction *deleteLayerAction = menu.addAction("Delete Layer");
    menu.addSeparator();
    QAction *moveLayerUpAction = menu.addAction("Move Layer Up");
    QAction *moveLayerDownAction = menu.addAction("Move Layer Down");
    menu.addSeparator();

    QAction *toggleVisibilityAction = menu.addAction(
        (layer && layer->isVisible()) ? "Hide Layer" : "Show Layer");
    toggleVisibilityAction->setCheckable(true);
    toggleVisibilityAction->setChecked(layer && layer->isVisible());

    QAction *toggleLockAction = menu.addAction(
        (layer && layer->isLocked()) ? "Unlock Layer" : "Lock Layer");
    toggleLockAction->setCheckable(true);
    toggleLockAction->setChecked(layer && layer->isLocked());

    resizeLayerAction->setEnabled(canvas_ && layer->itemCount() > 0 &&
                                  layer->isVisible() && !layer->isLocked());
    deleteLayerAction->setEnabled(layerCount > 1);
    mergeDownAction->setEnabled(layerIndex > 0);
    moveLayerUpAction->setEnabled(layerIndex >= 0 &&
                                  layerIndex < layerCount - 1);
    moveLayerDownAction->setEnabled(layerIndex > 0);

    QAction *chosen = menu.exec(globalPos);
    if (!chosen) {
      return;
    }
    if (chosen == addLayerAction) {
      onAddLayer();
      return;
    }

    if (!layerId.isNull()) {
      layerManager_->setActiveLayer(layerId);
    }

    if (chosen == renameLayerAction) {
      onRenameLayer();
    } else if (chosen == resizeLayerAction) {
      canvas_->scaleActiveLayer();
    } else if (chosen == duplicateLayerAction) {
      onDuplicateLayer();
    } else if (chosen == mergeDownAction) {
      onMergeDown();
    } else if (chosen == deleteLayerAction) {
      onDeleteLayer();
    } else if (chosen == moveLayerUpAction) {
      onMoveLayerUp();
    } else if (chosen == moveLayerDownAction) {
      onMoveLayerDown();
    } else if (chosen == toggleVisibilityAction) {
      onVisibilityToggled();
    } else if (chosen == toggleLockAction) {
      onLockToggled();
    }
    return;
  }

  QList<QTreeWidgetItem *> selectedTreeItems = layerTree_->selectedItems();
  QList<ItemId> selectedItemIds;
  bool canBringForward = false;
  bool canSendBackward = false;

  for (QTreeWidgetItem *item : selectedTreeItems) {
    if (!item || item->data(0, IsLayerRole).toBool()) {
      continue;
    }
    ItemId id = ItemId::fromString(item->data(0, ItemIdRole).toString());
    if (!id.isValid()) {
      continue;
    }
    selectedItemIds.append(id);
    if (Layer *owner = layerManager_->findLayerForItem(id)) {
      const int idx = owner->indexOfItem(id);
      if (idx > 0) {
        canSendBackward = true;
      }
      if (idx < owner->itemCount() - 1) {
        canBringForward = true;
      }
    }
  }

  const bool hasItems = !selectedItemIds.isEmpty();
  const bool hasCanvas = canvas_ && canvas_->scene();
  // Objects on hidden or locked layers cannot be selected on the canvas, so
  // the commands below would silently do nothing for them.
  const bool editable =
      hasCanvas && !canvas_->scene()->selectedItems().isEmpty();
  if (hasCanvas && !editable)
    menu.addAction(tr("Object or layer is hidden or locked"))
        ->setEnabled(false);

  QAction *deleteItemsAction = menu.addAction(
      selectedItemIds.size() > 1 ? "Delete Selected Items" : "Delete Item");
  QAction *mergeItemsAction = menu.addAction("Merge Selected");
  menu.addSeparator();
  QAction *bringToFrontAction = menu.addAction("Bring to Front");
  QAction *bringForwardAction = menu.addAction("Bring Forward");
  QAction *sendBackwardAction = menu.addAction("Send Backward");
  QAction *sendToBackAction = menu.addAction("Send to Back");

  deleteItemsAction->setEnabled(hasItems && editable);
  mergeItemsAction->setEnabled(editable && selectedItemIds.size() > 1);
  bringToFrontAction->setEnabled(hasItems && editable && canBringForward);
  bringForwardAction->setEnabled(hasItems && editable && canBringForward);
  sendBackwardAction->setEnabled(hasItems && editable && canSendBackward);
  sendToBackAction->setEnabled(hasItems && editable && canSendBackward);

  QAction *chosen = menu.exec(globalPos);
  if (!chosen || !hasCanvas) {
    return;
  }

  if (chosen == deleteItemsAction) {
    canvas_->deleteSelectedItems();
  } else if (chosen == mergeItemsAction) {
    canvas_->groupSelectedItems();
  } else if (chosen == bringToFrontAction) {
    canvas_->bringToFront();
  } else if (chosen == bringForwardAction) {
    canvas_->bringForward();
  } else if (chosen == sendBackwardAction) {
    canvas_->sendBackward();
  } else if (chosen == sendToBackAction) {
    canvas_->sendToBack();
  }
}

void LayerPanel::onRenameLayer() {
  if (!layerManager_) {
    return;
  }

  Layer *layer = layerManager_->activeLayer();
  if (!layer) {
    return;
  }

  // The modal dialog runs an event loop, so the layer this pointer refers to
  // may be gone (or no longer active) by the time it returns – re-resolve it
  // by id instead of writing through a stale pointer.
  const QUuid layerId = layer->id();

  bool ok = false;
  QString name = QInputDialog::getText(this, "Rename Layer",
                                       "Layer name:", QLineEdit::Normal,
                                       layer->name(), &ok);
  if (!ok) {
    return;
  }

  layer = layerManager_ ? layerManager_->layer(layerId) : nullptr;
  if (!layer) {
    return;
  }

  name = name.trimmed();
  if (name.isEmpty() || name == layer->name()) {
    return;
  }

  const QString previous = layer->name();
  layer->setName(name);
  layerManager_->notifyLayerChanged(layer);
  refreshLayerList();
  recordLayerEdit(
      tr("Rename Layer"), layerId,
      [previous](Layer &l) { l.setName(previous); },
      [name](Layer &l) { l.setName(name); });
}

QString LayerPanel::numberedName(QGraphicsItem *item,
                                 const QString &kind) const {
  QVariant number = item->data(kObjectNumberKey);
  if (!number.isValid()) {
    number = ++nameCounters_[kind];
    item->setData(kObjectNumberKey, number);
  }
  return QStringLiteral("%1 %2").arg(kind).arg(number.toInt());
}

// Number the objects bottom-up, so the oldest (lowest) one gets 1 although
// the list is filled from the top.
void LayerPanel::assignObjectNumbers() {
  if (!layerManager_ || !itemStore_)
    return;
  QList<ItemId> ids;
  for (int i = 0; i < layerManager_->layerCount(); ++i)
    ids.append(layerManager_->layer(i)->itemIds());
  bool anyNumbered = false;
  for (const ItemId &id : ids) {
    QGraphicsItem *item = itemStore_->item(id);
    anyNumbered =
        anyNumbered || (item && item->data(kObjectNumberKey).isValid());
  }
  if (!anyNumbered) // a new or freshly loaded document
    nameCounters_.clear();
  for (const ItemId &id : ids)
    itemDescription(id);
}

QString LayerPanel::itemDescription(const ItemId &id) const {
  if (!itemStore_)
    return id.toString().left(8);

  QGraphicsItem *item = itemStore_->item(id);
  if (!item)
    return "(deleted)";

  const auto textName = [](const QString &kind, const QString &text) {
    const QString line = text.simplified().left(24);
    return line.isEmpty() ? kind : QString("%1: %2").arg(kind, line);
  };

  QString name;
  if (dynamic_cast<QGraphicsRectItem *>(item)) {
    name = numberedName(item, tr("Rectangle"));
  } else if (dynamic_cast<QGraphicsEllipseItem *>(item)) {
    name = numberedName(item, tr("Ellipse"));
  } else if (auto *text = dynamic_cast<QGraphicsTextItem *>(item)) {
    name = textName(tr("Text"), text->toPlainText());
  } else if (dynamic_cast<QGraphicsLineItem *>(item)) {
    name = numberedName(item, tr("Line"));
  } else if (auto *wire = dynamic_cast<WireItem *>(item)) {
    name = numberedName(item, tr("Wire"));
    // Say what the wire connects: that is what tells wires apart.
    const ItemId from = itemStore_->idForItem(wire->sourceElement());
    const ItemId to = itemStore_->idForItem(wire->destElement());
    if (from.isValid() && to.isValid())
      name += QString(" (%1 to %2)")
                  .arg(itemDescription(from), itemDescription(to));
  } else if (dynamic_cast<QGraphicsPathItem *>(item)) {
    name =
        numberedName(item, item->data(AppConstants::HighlighterDataKey).toBool()
                               ? tr("Highlight")
                               : tr("Path"));
  } else if (dynamic_cast<MermaidTextItem *>(item)) {
    name = numberedName(item, tr("Mermaid Diagram"));
  } else if (auto *arch = dynamic_cast<ArchitectureElementItem *>(item)) {
    name =
        arch->isRenamed() ? arch->label() : numberedName(item, arch->label());
  } else if (auto *elec = dynamic_cast<ElectronicsElementItem *>(item)) {
    // Labels are schematic letters, so read like designators: R1, C2.
    name =
        elec->isRenamed() ? elec->label() : numberedName(item, elec->label());
    name.remove(name.lastIndexOf(' '), 1);
  } else if (auto *image = dynamic_cast<QGraphicsPixmapItem *>(item)) {
    name = QString("%1 (%2\u00d7%3)")
               .arg(numberedName(item, tr("Image")))
               .arg(image->pixmap().width())
               .arg(image->pixmap().height());
  } else if (auto *group = dynamic_cast<QGraphicsItemGroup *>(item)) {
    // Detect arrow groups: a line + polygon child pair
    const QList<QGraphicsItem *> children = group->childItems();
    bool hasLine = false, hasPoly = false;
    for (QGraphicsItem *c : children) {
      hasLine = hasLine || dynamic_cast<QGraphicsLineItem *>(c);
      hasPoly = hasPoly || dynamic_cast<QGraphicsPolygonItem *>(c);
    }
    if (children.size() == 2 && hasLine && hasPoly)
      name = numberedName(item, tr("Arrow"));
    else
      name = tr("%1 (%2 objects)")
                 .arg(numberedName(item, tr("Group")))
                 .arg(children.size());
  } else if (auto *polygon = dynamic_cast<QGraphicsPolygonItem *>(item)) {
    name = numberedName(item, polygon->polygon().size() == 4 ? tr("Diamond")
                                                             : tr("Polygon"));
  } else if (auto *latexText = dynamic_cast<LatexTextItem *>(item)) {
    name = textName(tr("Text"), latexText->text());
  } else if (auto *pathText = dynamic_cast<TextOnPathItem *>(item)) {
    name = textName(tr("Path Text"), pathText->text());
  } else if (dynamic_cast<RasterLayerItem *>(item)) {
    name = tr("Pixels");
  } else if (dynamic_cast<BrushStrokeItem *>(item)) {
    name = numberedName(item, tr("Brush Stroke"));
  } else {
    name = numberedName(item, tr("Element"));
  }

  // Object locks (not layer locks): such objects cannot be picked on the
  // canvas, so the list has to say why.
  if (item->data(0).toString() == QLatin1String("locked"))
    name += tr(" [locked]");
  return name;
}

QIcon LayerPanel::itemThumbnail(const ItemId &id) const {
  QGraphicsItem *item = itemStore_ ? itemStore_->item(id) : nullptr;
  if (!item || !showThumbnails_)
    return QIcon();

  QRectF bounds = item->boundingRect();
  if (item->type() == RasterLayerItem::Type)
    bounds =
        QRectF(static_cast<RasterLayerItem *>(item)->surface().opaqueBounds());
  if (dynamic_cast<QGraphicsItemGroup *>(item))
    bounds = item->childrenBoundingRect();
  bounds = item->mapToScene(bounds).boundingRect();

  const QSizeF size(kThumbnailSize);
  const qreal dpr = devicePixelRatioF();
  QPixmap pixmap((size * dpr).toSize());
  pixmap.setDevicePixelRatio(dpr);
  pixmap.fill(canvas_ ? canvas_->backgroundColor() : QColor(Qt::black));
  const qreal scale = qMin((size.width() - 4) / qMax(bounds.width(), 1.0),
                           (size.height() - 4) / qMax(bounds.height(), 1.0));
  // Painted large and then smoothed down. Diagram elements cache themselves as
  // pixmaps and come out cropped if painted below their natural size.
  const bool cachesItself = dynamic_cast<ArchitectureElementItem *>(item) ||
                            dynamic_cast<ElectronicsElementItem *>(item) ||
                            dynamic_cast<QGraphicsItemGroup *>(item);
  const qreal sample =
      cachesItself ? qBound(4.0, std::ceil(1.0 / scale), 10.0) : 4.0;
  const QTransform view =
      QTransform::fromTranslate(-bounds.center().x(), -bounds.center().y()) *
      QTransform::fromScale(scale * sample, scale * sample) *
      QTransform::fromTranslate(size.width() * sample / 2,
                                size.height() * sample / 2);
  QImage large((size * sample).toSize(), QImage::Format_ARGB32_Premultiplied);
  large.fill(Qt::transparent);
  {
    QPainter painter(&large);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    paintThumbnail(painter, item, view, 1.5 * sample);
  }
  const QImage small = large.scaled(
      (size * dpr).toSize(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
  QPainter painter(&pixmap);
  // Repeating keeps hairlines visible; opaque pixels are unaffected.
  for (int pass = 0; pass < 3; ++pass)
    painter.drawImage(QRectF(QPointF(), size), small);
  painter.end();
  return QIcon(pixmap);
}
