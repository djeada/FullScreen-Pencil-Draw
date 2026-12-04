/**
 * @file layer_panel.cpp
 * @brief Implementation of the layer panel widget.
 */
#include "layer_panel.h"
#include "../core/action.h"
#include "../core/item_store.h"
#include "../core/layer.h"
#include "../core/scene_controller.h"
#include "../core/theme_manager.h"
#include "animated_button.h"
#include "architecture_elements.h"
#include "brush_stroke_item.h"
#include "canvas.h"
#include "electronics_elements.h"
#include "latex_text_item.h"
#include "mermaid_text_item.h"
#include "raster_layer_item.h"
#include "text_on_path_item.h"
#include "wire_item.h"
#include <QDropEvent>
#include <QGraphicsEllipseItem>
#include <QGraphicsItemGroup>
#include <QGraphicsLineItem>
#include <QGraphicsPathItem>
#include <QGraphicsPixmapItem>
#include <QGraphicsPolygonItem>
#include <QGraphicsRectItem>
#include <QGraphicsTextItem>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHash>
#include <QHeaderView>
#include <QIcon>
#include <QInputDialog>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPointer>
#include <QScrollArea>
#include <QTimer>
#include <QVBoxLayout>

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

void LayerTreeWidget::dropEvent(QDropEvent *event) {
  if (!layerManager_) {
    QTreeWidget::dropEvent(event);
    return;
  }

  // Get dragged item before Qt processes the drop
  QList<QTreeWidgetItem *> draggedItems = selectedItems();
  if (draggedItems.isEmpty()) {
    QTreeWidget::dropEvent(event);
    return;
  }

  QTreeWidgetItem *draggedItem = draggedItems.first();

  // Only allow reordering child items (not layers)
  bool isLayer = draggedItem->data(0, LayerPanel::IsLayerRole).toBool();
  if (isLayer) {
    event->ignore();
    return;
  }

  // Get the item being dragged
  ItemId itemId = ItemId::fromString(
      draggedItem->data(0, LayerPanel::ItemIdRole).toString());
  QUuid layerId(draggedItem->data(0, LayerPanel::LayerIdRole).toString());
  int oldItemIndex = draggedItem->data(0, LayerPanel::ItemIndexRole).toInt();

  // Find drop target
  QTreeWidgetItem *dropTarget = itemAt(event->position().toPoint());
  if (!dropTarget) {
    event->ignore();
    return;
  }

  // Determine parent (must be same layer)
  QTreeWidgetItem *targetParent = dropTarget->parent();
  bool droppingOnLayer = dropTarget->data(0, LayerPanel::IsLayerRole).toBool();

  if (droppingOnLayer) {
    targetParent = dropTarget;
  }

  if (!targetParent) {
    event->ignore();
    return;
  }

  // Verify same layer
  QUuid targetLayerId(
      targetParent->data(0, LayerPanel::LayerIdRole).toString());
  if (targetLayerId != layerId) {
    event->ignore();
    return;
  }

  // Calculate new index from drop position
  // Tree shows items in reverse z-order (highest first), so we need to convert
  DropIndicatorPosition dropPos = dropIndicatorPosition();
  int visualIndex = 0;
  if (droppingOnLayer) {
    // Dropping on the layer itself means top of list = highest z
    visualIndex = 0;
  } else {
    visualIndex = targetParent->indexOfChild(dropTarget);
    if (dropPos == QAbstractItemView::BelowItem) {
      visualIndex += 1;
    }
  }

  // Convert visual index (0 = top = highest z) to layer index
  Layer *layer = layerManager_->layer(layerId);
  if (!layer) {
    event->ignore();
    return;
  }
  int totalItems = layer->itemCount();
  // visualIndex is an insertion point in the list that still contains the
  // dragged row; once that row is taken out, points below it shift up.
  const int oldVisualIndex = totalItems - 1 - oldItemIndex;
  if (visualIndex > oldVisualIndex)
    visualIndex -= 1;
  int newItemIndex = totalItems - 1 - visualIndex;
  if (newItemIndex < 0)
    newItemIndex = 0;
  if (newItemIndex >= totalItems)
    newItemIndex = totalItems - 1;

  if (newItemIndex != oldItemIndex && itemId.isValid()) {
    layerManager_->reorderItem(itemId, newItemIndex);
  }

  // Don't let Qt handle the default move — we rebuild the tree via refresh
  event->accept();
  emit itemReordered();
}

LayerPanel::LayerPanel(LayerManager *manager, QWidget *parent)
    : QDockWidget("Layers", parent), layerManager_(manager),
      itemStore_(nullptr), canvas_(nullptr), updatingSelection_(false) {
  setupUI();
  refreshLayerList();

  // Connect tree widget reorder signal
  connect(layerTree_, &LayerTreeWidget::itemReordered, this,
          &LayerPanel::refreshLayerList);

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
  }

  connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
          [this]() { applyTheme(); });
}

LayerPanel::~LayerPanel() = default;

void LayerPanel::setCanvas(Canvas *canvas) {
  if (canvas_ && canvas_->scene()) {
    disconnect(canvas_->scene(), nullptr, this, nullptr);
  }
  if (canvas_ && canvas_->sceneController()) {
    disconnect(canvas_->sceneController(), nullptr, this, nullptr);
  }

  canvas_ = canvas;
  if (canvas_ && canvas_->scene()) {
    connect(canvas_->scene(), &QGraphicsScene::selectionChanged, this,
            &LayerPanel::onCanvasSelectionChanged);
  }
  // Refresh tree when items are actually added/removed (not on every canvas
  // modification, which fires too often and destroys tree state mid-click).
  if (canvas_ && canvas_->sceneController()) {
    connect(canvas_->sceneController(), &SceneController::itemAdded, this,
            &LayerPanel::refreshLayerList);
    connect(canvas_->sceneController(), &SceneController::itemRemoved, this,
            &LayerPanel::refreshLayerList);
    connect(canvas_->sceneController(), &SceneController::itemRestored, this,
            &LayerPanel::refreshLayerList);
  }
}

void LayerPanel::setItemStore(ItemStore *store) {
  // Disconnect from the previous store if any
  if (itemStore_) {
    disconnect(itemStore_, nullptr, this, nullptr);
  }
  itemStore_ = store;
  if (store) {
    // Refresh the layer tree when items are restored or deleted directly
    // through ItemStore (e.g. during undo/redo which bypasses SceneController).
    // Use QTimer::singleShot to defer until all action callbacks complete.
    connect(store, &ItemStore::itemRestored, this, [this]() {
      QTimer::singleShot(0, this, &LayerPanel::refreshLayerList);
    });
    connect(store, &ItemStore::itemAboutToBeDeleted, this, [this]() {
      QTimer::singleShot(0, this, &LayerPanel::refreshLayerList);
    });
  }
}

void LayerPanel::setupUI() {
  QWidget *container = new QWidget(this);
  QVBoxLayout *mainLayout = new QVBoxLayout(container);
  mainLayout->setContentsMargins(10, 10, 10, 10);
  mainLayout->setSpacing(10);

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
  // The tree is what grows with the dock (it used to be capped while an
  // empty stretch below the controls took the space, so tall docks still
  // showed only a few rows); a minimum keeps several rows visible.
  layerTree_->setMinimumHeight(160);
  layerTree_->setContextMenuPolicy(Qt::CustomContextMenu);
  connect(layerTree_, &QTreeWidget::itemSelectionChanged, this,
          &LayerPanel::onTreeSelectionChanged);
  connect(layerTree_, &QWidget::customContextMenuRequested, this,
          &LayerPanel::onLayerTreeContextMenuRequested);
  mainLayout->addWidget(layerTree_, 1);

  // Layer controls row 1 - Add/Delete/Duplicate/Merge
  QHBoxLayout *controlsRow1 = new QHBoxLayout();
  controlsRow1->setSpacing(6);
  controlsRow1->setAlignment(Qt::AlignHCenter);

  addButton_ = new AnimatedPushButton("", container);
  addButton_->setToolTip("Add new layer");
  applyLayerButtonIcon(addButton_, ":/ui-icons/layer_add.svg", "+");
  addButton_->setFixedSize(40, 40);
  static_cast<AnimatedPushButton *>(addButton_)
      ->setVariant(AnimatedButtonBase::Variant::Compact);
  connect(addButton_, &QPushButton::clicked, this, &LayerPanel::onAddLayer);
  controlsRow1->addWidget(addButton_);

  deleteButton_ = new AnimatedPushButton("", container);
  deleteButton_->setToolTip("Delete layer");
  applyLayerButtonIcon(deleteButton_, ":/ui-icons/layer_delete.svg", "-");
  deleteButton_->setFixedSize(40, 40);
  static_cast<AnimatedPushButton *>(deleteButton_)
      ->setVariant(AnimatedButtonBase::Variant::Compact);
  connect(deleteButton_, &QPushButton::clicked, this,
          &LayerPanel::onDeleteLayer);
  controlsRow1->addWidget(deleteButton_);

  duplicateButton_ = new AnimatedPushButton("", container);
  duplicateButton_->setToolTip("Duplicate layer");
  applyLayerButtonIcon(duplicateButton_, ":/ui-icons/layer_duplicate.svg", "D");
  duplicateButton_->setFixedSize(40, 40);
  static_cast<AnimatedPushButton *>(duplicateButton_)
      ->setVariant(AnimatedButtonBase::Variant::Compact);
  connect(duplicateButton_, &QPushButton::clicked, this,
          &LayerPanel::onDuplicateLayer);
  controlsRow1->addWidget(duplicateButton_);

  mergeButton_ = new AnimatedPushButton("", container);
  mergeButton_->setToolTip("Merge with layer below");
  applyLayerButtonIcon(mergeButton_, ":/ui-icons/layer_merge_down.svg", "M");
  mergeButton_->setFixedSize(40, 40);
  static_cast<AnimatedPushButton *>(mergeButton_)
      ->setVariant(AnimatedButtonBase::Variant::Compact);
  connect(mergeButton_, &QPushButton::clicked, this, &LayerPanel::onMergeDown);
  controlsRow1->addWidget(mergeButton_);

  mainLayout->addLayout(controlsRow1);

  // Layer controls row 2 - Move/Visibility/Lock
  QHBoxLayout *controlsRow2 = new QHBoxLayout();
  controlsRow2->setSpacing(6);
  controlsRow2->setAlignment(Qt::AlignHCenter);

  moveUpButton_ = new AnimatedPushButton("", container);
  moveUpButton_->setToolTip("Move layer up");
  applyLayerButtonIcon(moveUpButton_, ":/ui-icons/layer_move_up.svg", "U");
  moveUpButton_->setFixedSize(40, 40);
  static_cast<AnimatedPushButton *>(moveUpButton_)
      ->setVariant(AnimatedButtonBase::Variant::Compact);
  connect(moveUpButton_, &QPushButton::clicked, this,
          &LayerPanel::onMoveLayerUp);
  controlsRow2->addWidget(moveUpButton_);

  moveDownButton_ = new AnimatedPushButton("", container);
  moveDownButton_->setToolTip("Move layer down");
  applyLayerButtonIcon(moveDownButton_, ":/ui-icons/layer_move_down.svg", "D");
  moveDownButton_->setFixedSize(40, 40);
  static_cast<AnimatedPushButton *>(moveDownButton_)
      ->setVariant(AnimatedButtonBase::Variant::Compact);
  connect(moveDownButton_, &QPushButton::clicked, this,
          &LayerPanel::onMoveLayerDown);
  controlsRow2->addWidget(moveDownButton_);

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
  controlsRow2->addWidget(visibilityButton_);

  lockButton_ = new AnimatedPushButton("", container);
  lockButton_->setToolTip("Toggle lock");
  applyLayerButtonIcon(lockButton_, ":/ui-icons/layer_lock.svg", "L");
  lockButton_->setFixedSize(40, 40);
  lockButton_->setCheckable(true);
  static_cast<AnimatedPushButton *>(lockButton_)
      ->setVariant(AnimatedButtonBase::Variant::Compact);
  connect(lockButton_, &QPushButton::clicked, this, &LayerPanel::onLockToggled);
  controlsRow2->addWidget(lockButton_);

  mainLayout->addLayout(controlsRow2);

  // Layer controls row 3 - Merge Items/Flatten All
  QHBoxLayout *controlsRow3 = new QHBoxLayout();
  controlsRow3->setSpacing(6);
  controlsRow3->setAlignment(Qt::AlignHCenter);

  mergeItemsButton_ = new AnimatedPushButton("Grp", container);
  mergeItemsButton_->setToolTip("Merge selected items into group");
  applyLayerButtonIcon(mergeItemsButton_, ":/ui-icons/layer_group.svg", "G");
  mergeItemsButton_->setFixedSize(40, 40);
  static_cast<AnimatedPushButton *>(mergeItemsButton_)
      ->setVariant(AnimatedButtonBase::Variant::Compact);
  connect(mergeItemsButton_, &QPushButton::clicked, this,
          &LayerPanel::onMergeSelectedItems);
  controlsRow3->addWidget(mergeItemsButton_);

  flattenButton_ = new AnimatedPushButton("Flat", container);
  flattenButton_->setToolTip("Flatten all layers into one");
  applyLayerButtonIcon(flattenButton_, ":/ui-icons/layer_flatten.svg", "F");
  flattenButton_->setFixedSize(40, 40);
  static_cast<AnimatedPushButton *>(flattenButton_)
      ->setVariant(AnimatedButtonBase::Variant::Compact);
  connect(flattenButton_, &QPushButton::clicked, this,
          &LayerPanel::onFlattenAll);
  controlsRow3->addWidget(flattenButton_);

  mainLayout->addLayout(controlsRow3);

  // Opacity control
  QGroupBox *opacityGroup = new QGroupBox("Layer Opacity", container);
  QHBoxLayout *opacityLayout = new QHBoxLayout(opacityGroup);
  opacityLayout->setContentsMargins(8, 12, 8, 8);

  opacitySlider_ = new QSlider(Qt::Horizontal, opacityGroup);
  opacitySlider_->setRange(0, 100);
  opacitySlider_->setValue(100);
  opacitySlider_->setMinimumHeight(24);
  connect(opacitySlider_, &QSlider::valueChanged, this,
          &LayerPanel::onOpacityChanged);
  opacityLayout->addWidget(opacitySlider_);

  opacityLabel_ = new QLabel("100%", opacityGroup);
  opacityLabel_->setMinimumWidth(45);
  opacityLayout->addWidget(opacityLabel_);

  mainLayout->addWidget(opacityGroup);

  // Blend mode control
  QGroupBox *blendGroup = new QGroupBox("Blend Mode", container);
  QHBoxLayout *blendLayout = new QHBoxLayout(blendGroup);
  blendLayout->setContentsMargins(8, 12, 8, 8);

  blendModeCombo_ = new QComboBox(blendGroup);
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
  connect(blendModeCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged),
          this, &LayerPanel::onBlendModeChanged);
  blendLayout->addWidget(blendModeCombo_);

  mainLayout->addWidget(blendGroup);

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
  setMinimumWidth(200);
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
      QTreeWidget::branch {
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
      QTreeWidget::branch {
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
                             : QString()));
    if (isActive)
      layerItem->setBackground(0, QColor(249, 115, 22, 45));
    layerItem->setData(0, LayerIdRole, layer->id().toString());
    layerItem->setData(0, IsLayerRole, true);
    // Layers accept drops (items can be reordered within)
    layerItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable |
                        Qt::ItemIsDropEnabled);

    // Add items in reverse order (top item first = last in itemIds)
    const QList<ItemId> &ids = layer->itemIds();
    for (int j = ids.size() - 1; j >= 0; --j) {
      QTreeWidgetItem *childItem = new QTreeWidgetItem(layerItem);
      childItem->setText(0, itemDescription(ids[j]));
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
  if (lastMatch)
    layerTree_->scrollToItem(lastMatch);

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
    opacitySlider_->setValue(static_cast<int>(layer->opacity() * 100));
    opacitySlider_->blockSignals(false);
    opacityLabel_->setText(
        QString("%1%").arg(static_cast<int>(layer->opacity() * 100)));

    blendModeCombo_->blockSignals(true);
    int modeIndex =
        blendModeCombo_->findData(static_cast<int>(layer->blendMode()));
    if (modeIndex >= 0) {
      blendModeCombo_->setCurrentIndex(modeIndex);
    }
    blendModeCombo_->blockSignals(false);

    visibilityButton_->setChecked(layer->isVisible());
    lockButton_->setChecked(layer->isLocked());
  }
}

void LayerPanel::onAddLayer() {
  if (layerManager_) {
    int count = layerManager_->layerCount();
    layerManager_->createLayer(QString("Layer %1").arg(count + 1));
    // Draw on the layer the user just added.
    layerManager_->setActiveLayer(layerManager_->layerCount() - 1);
    emit addLayerRequested();
  }
}

void LayerPanel::onAddRasterLayer() {
  if (layerManager_) {
    int count = layerManager_->layerCount();
    layerManager_->createLayer(QString("Raster %1").arg(count + 1),
                               Layer::Type::Raster);
    layerManager_->setActiveLayer(layerManager_->layerCount() - 1);
    emit addLayerRequested();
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

  int activeIndex = layerManager_->activeLayerIndex();
  if (activeIndex >= 0) {
    Layer *layer = layerManager_->layer(activeIndex);
    if (layer && layer->itemCount() > 0) {
      QMessageBox::StandardButton reply = QMessageBox::question(
          this, "Delete Layer",
          QString("Layer '%1' contains %2 items. Delete anyway?")
              .arg(layer->name())
              .arg(layer->itemCount()),
          QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
      if (reply != QMessageBox::Yes) {
        return;
      }
    }
    // Park the items so Undo can bring the whole layer back.
    const LayerStackState before = layerManager_->captureState();
    QList<ItemId> parked;
    if (layer)
      parked = layer->itemIds();
    if (!layerManager_->deleteLayer(activeIndex, /*keepItemsForUndo=*/true))
      return;
    const LayerStackState after = layerManager_->captureState();
    if (canvas_) {
      QPointer<LayerManager> layers(layerManager_);
      QPointer<LayerPanel> self(this);
      ItemStore *store = itemStore_;
      canvas_->addAction(std::make_unique<CallbackAction>(
          tr("Delete Layer"),
          [layers, store, parked, before]() {
            if (store)
              for (const ItemId &id : parked)
                store->restoreItem(id);
            if (layers)
              layers->restoreState(before);
          },
          [layers, store, parked, after]() {
            if (store)
              for (const ItemId &id : parked)
                store->scheduleDelete(id, true);
            if (layers)
              layers->restoreState(after);
          }));
    }
    emit deleteLayerRequested();
  }
}

// Index 0 is the bottom of the stack and the tree lists the top layer first,
// so "up" on screen means a higher index (LayerManager::moveLayerDown).
void LayerPanel::onMoveLayerUp() {
  if (layerManager_) {
    int activeIndex = layerManager_->activeLayerIndex();
    layerManager_->moveLayerDown(activeIndex);
  }
}

void LayerPanel::onMoveLayerDown() {
  if (layerManager_) {
    int activeIndex = layerManager_->activeLayerIndex();
    layerManager_->moveLayerUp(activeIndex);
  }
}

void LayerPanel::onDuplicateLayer() {
  if (layerManager_) {
    int activeIndex = layerManager_->activeLayerIndex();
    layerManager_->duplicateLayer(activeIndex);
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
  const LayerStackState before = layerManager_->captureState();
  if (layerManager_->mergeDown(activeIndex))
    recordLayerStructureChange(tr("Merge Down"), before);
}

void LayerPanel::recordLayerStructureChange(const QString &description,
                                            const LayerStackState &before) {
  if (!canvas_ || !layerManager_)
    return;
  const LayerStackState after = layerManager_->captureState();
  QPointer<LayerManager> layers(layerManager_);
  canvas_->addAction(std::make_unique<CallbackAction>(
      description,
      [layers, before]() {
        if (layers)
          layers->restoreState(before);
      },
      [layers, after]() {
        if (layers)
          layers->restoreState(after);
      }));
  refreshLayerList();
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
    recordLayerStructureChange(tr("Flatten"), before);
}

void LayerPanel::onTreeSelectionChanged() {
  if (!layerManager_ || updatingSelection_)
    return;

  QList<QTreeWidgetItem *> selected = layerTree_->selectedItems();
  if (selected.isEmpty())
    return;

  // Gather all data from tree items BEFORE triggering any signals that
  // could call refreshLayerList() and destroy the tree items.
  QTreeWidgetItem *first = selected.first();
  bool isLayer = first->data(0, IsLayerRole).toBool();
  QUuid layerId(first->data(0, LayerIdRole).toString());

  QList<ItemId> selectedItemIds;
  if (!isLayer) {
    for (QTreeWidgetItem *sel : selected) {
      if (sel->data(0, IsLayerRole).toBool())
        continue;
      selectedItemIds.append(
          ItemId::fromString(sel->data(0, ItemIdRole).toString()));
    }
  }

  // Now safe to trigger signals — tree items may be destroyed after this
  updatingSelection_ = true;
  layerManager_->setActiveLayer(layerId);

  if (!isLayer && canvas_ && canvas_->scene() && itemStore_) {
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
      layer->setOpacity(value / 100.0);
      opacityLabel_->setText(QString("%1%").arg(value));
      layerManager_->notifyLayerChanged(layer);
    }
  }
}

void LayerPanel::onBlendModeChanged(int index) {
  if (layerManager_) {
    Layer *layer = layerManager_->activeLayer();
    if (layer && index >= 0) {
      auto mode = static_cast<Layer::BlendMode>(
          blendModeCombo_->itemData(index).toInt());
      layer->setBlendMode(mode);
      layerManager_->notifyLayerChanged(layer);
      if (canvas_) {
        canvas_->viewport()->update();
      }
    }
  }
}

void LayerPanel::onVisibilityToggled() {
  if (layerManager_) {
    Layer *layer = layerManager_->activeLayer();
    if (layer) {
      layer->setVisible(!layer->isVisible());
      layerManager_->notifyLayerChanged(layer);
      visibilityButton_->setChecked(layer->isVisible());
      refreshLayerList();
    }
  }
}

void LayerPanel::onLockToggled() {
  if (layerManager_) {
    Layer *layer = layerManager_->activeLayer();
    if (layer) {
      layer->setLocked(!layer->isLocked());
      layerManager_->notifyLayerChanged(layer);
      lockButton_->setChecked(layer->isLocked());
      refreshLayerList();
    }
  }
}

void LayerPanel::onTreeItemDropped(QTreeWidgetItem *item, int fromIndex,
                                   int toIndex) {
  Q_UNUSED(item);
  Q_UNUSED(fromIndex);
  Q_UNUSED(toIndex);
  // Handled via dropEvent override in tree widget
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

  QAction *deleteItemsAction = menu.addAction(
      selectedItemIds.size() > 1 ? "Delete Selected Items" : "Delete Item");
  QAction *mergeItemsAction = menu.addAction("Merge Selected");
  menu.addSeparator();
  QAction *bringToFrontAction = menu.addAction("Bring to Front");
  QAction *bringForwardAction = menu.addAction("Bring Forward");
  QAction *sendBackwardAction = menu.addAction("Send Backward");
  QAction *sendToBackAction = menu.addAction("Send to Back");

  deleteItemsAction->setEnabled(hasItems && hasCanvas);
  mergeItemsAction->setEnabled(hasCanvas && selectedItemIds.size() > 1);
  bringToFrontAction->setEnabled(hasItems && hasCanvas && canBringForward);
  bringForwardAction->setEnabled(hasItems && hasCanvas && canBringForward);
  sendBackwardAction->setEnabled(hasItems && hasCanvas && canSendBackward);
  sendToBackAction->setEnabled(hasItems && hasCanvas && canSendBackward);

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

  layer->setName(name);
  layerManager_->notifyLayerChanged(layer);
  refreshLayerList();
}

QString LayerPanel::itemDescription(const ItemId &id) const {
  if (!itemStore_)
    return id.toString().left(8);

  QGraphicsItem *item = itemStore_->item(id);
  if (!item)
    return "(deleted)";

  if (dynamic_cast<QGraphicsRectItem *>(item))
    return "Rectangle";
  if (dynamic_cast<QGraphicsEllipseItem *>(item))
    return "Ellipse";
  if (auto *text = dynamic_cast<QGraphicsTextItem *>(item)) {
    QString t = text->toPlainText().left(20);
    return t.isEmpty() ? "Text" : QString("Text: %1").arg(t);
  }
  if (dynamic_cast<QGraphicsLineItem *>(item))
    return "Line";
  if (dynamic_cast<WireItem *>(item))
    return "Wire";
  if (dynamic_cast<QGraphicsPathItem *>(item))
    return "Path";
  if (dynamic_cast<MermaidTextItem *>(item))
    return "Mermaid Diagram";
  if (auto *arch = dynamic_cast<ArchitectureElementItem *>(item))
    return QString("Element: %1").arg(arch->label());
  if (auto *elec = dynamic_cast<ElectronicsElementItem *>(item))
    return QString("Element: %1").arg(elec->label());
  if (dynamic_cast<QGraphicsPixmapItem *>(item))
    return "Image";
  if (auto *group = dynamic_cast<QGraphicsItemGroup *>(item)) {
    // Detect arrow groups: a line + polygon child pair
    QList<QGraphicsItem *> children = group->childItems();
    if (children.size() == 2) {
      bool hasLine = false, hasPoly = false;
      for (QGraphicsItem *c : children) {
        if (dynamic_cast<QGraphicsLineItem *>(c))
          hasLine = true;
        if (dynamic_cast<QGraphicsPolygonItem *>(c))
          hasPoly = true;
      }
      if (hasLine && hasPoly)
        return "Arrow";
    }
    return "Group";
  }
  if (dynamic_cast<QGraphicsPolygonItem *>(item))
    return "Polygon";
  if (auto *latexText = dynamic_cast<LatexTextItem *>(item)) {
    QString t = latexText->text().left(20);
    return t.isEmpty() ? "Text" : QString("Text: %1").arg(t);
  }
  if (auto *pathText = dynamic_cast<TextOnPathItem *>(item)) {
    QString t = pathText->text().left(20);
    return t.isEmpty() ? "Path Text" : QString("Path Text: %1").arg(t);
  }

  if (dynamic_cast<RasterLayerItem *>(item))
    return tr("Pixels");
  if (dynamic_cast<BrushStrokeItem *>(item))
    return tr("Brush Stroke");
  return "Element";
}
