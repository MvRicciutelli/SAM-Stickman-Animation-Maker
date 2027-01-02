#include "widget.h"
#include "ui_widget.h"
#include "sleeper.h"
#include <climits>
#include <QGraphicsRectItem>
#include <QGraphicsView>
#include <QGraphicsScene>
#include <frame.h>
#include <animation.h>
#include <QPen>
#include <QIcon>
#include <QVariant>
#include <QDebug>
#include <QColorDialog>
#include <QInputDialog>
#include <QLineEdit>
#include <QThread>
#include <QTimer>
#include <QProcess>
#include <QDir>
#include <QStandardPaths>
#include <QFileDialog>
#include <QDirIterator>
#include <QFileInfo>
#include <QJsonObject>
#include <QJsonDocument>
#include <QFile>
#include <QMessageBox>
#include <QtAlgorithms>
#include <algorithm>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QPushButton>
#include <QButtonGroup>
#include <QToolButton>
#include <QPixmap>
#include <QPainter>
#include <QPainterPath>
#include <QSignalBlocker>
#include <QComboBox>
#include <QStandardItemModel>
#include <QFontComboBox>
#include <QMenu>
#include "layeroptionsdialog.h"
#include <QTextEdit>
#include <QSplitter>
#include <QStackedWidget>
#include <QScrollArea>
#include <QShortcut>
#include "shortcuts.h"
#include <QTabBar>
#include <QtMath>
#include <QStyle>
#include <QDialog>
#include <QDialogButtonBox>
#include <QRadioButton>
#include <QApplication>
#include "contentseed.h"
#include "ffmpegexport.h"
#include "version.h"
#include "advancedtab.h"
#include "advancedlinewidget.h"
#include "advancedcirclewidget.h"
#include "advancedtaperwidget.h"
#include "uiItems.h"
#include "imageexport.h"
#include "abrbrush.h"
#include "brushpicker.h"
#include "gradientdialog.h"
#include "patternlibrary.h"
#include "textureoptionsdialog.h"
#include "toolpalette.h"
#define DEFAULTWIDTH 720
#define DEFAULTHEIGHT 480
#define DEFAULTFPS 24
#define DEFAULTAUTOSAVE 50
#define DEFAULTHANDLES 10
//#include "QVideoEncoder.h"
//#include "QVideoDecoder.h"
QString image_name_buffer;
QGraphicsScene *scene;
Ui::Widget *my_ui;
MyView* V;
QList <StickFigure*> layer_list;
QTextEdit * stick_figure_name_text;
QGraphicsRectItem *my_rect;
QGraphicsRectItem *limit_rect;
QDir program_folder;
QDir lib_folder;
QDir brush_folder; ///< cartella pennelli .abr, accanto a Libraries/myStickFigures (creata in CreatePaths)
QDir pattern_folder; ///< cartella pattern .pat, gemella di Brushes: il suo path è l'unico argomento di PatternLibrary (creata in CreatePaths)
QDir temp_render_folder;
QDir my_animations_folder;
QDir my_stick_figures_folder;
QDir my_video_export_folder;
// -----------------
QComboBox * fill_type_combo = nullptr;   ///< vedi uiItems.h: la costruisce BuildStyleCombos(), la disabilita UpdateSliders()
QComboBox * convert_type_combo = nullptr; ///< vedi uiItems.h: riga "Convert to", spostata da UpdateTab()
QComboBox * stroke_type_combo = nullptr; ///< idem, per il contorno
QCheckBox * brush_follows_check = nullptr; ///< idem: l'ancoraggio della texture allo stick
QCheckBox * texture_tiled_check = nullptr; ///< idem: la ripetizione della tile nel riempimento
QCheckBox * fill_texture_arrow_check = nullptr;   ///< idem: accende la freccia della texture di riempimento
QCheckBox * stroke_texture_arrow_check = nullptr; ///< idem, per quella del contorno
QSpinBox* fps_spin_box;
QSlider* img_rotation_slider;
QSpinBox * onion_skin_sb;
QSpinBox * img_h_offset_spinbox;
QSpinBox * img_v_offset_spinbox;
QSpinBox * img_width_spinbox;
QSpinBox * img_height_spinbox;
QSpinBox * img_rotation_spinbox;
QSpinBox * pen_opacity_spinbox;
QSpinBox * brush_opacity_spinbox;
QSpinBox* line_edit_thickness_width_spinbox;
QDoubleSpinBox * elongate_spinbox;
QSlider * pen_opacity_slider;
QSlider * brush_opacity_slider;
QSlider * depth_slider;
QSpinBox *stick_figure_scale_spinbox;
QSpinBox *stick_figure_rotation_spinbox;
QDoubleSpinBox * depth_spinbox;
QListWidget * my_stick_figure_widget_list;
QListWidget * my_frame_widget_list;
QListWidget * my_library_list_widget ;
QListWidget * my_current_library_widget;
QLabel * dbg_lbl;
QSlider* img_h_offset_slider;
QSlider* img_v_offset_slider;
QSlider* img_width_slider;
QSlider* img_height_slider;
QSlider* taper_w_slider;
QSlider* advanced_rect_slider;
QSlider* edit_line_thickness_slider;
QSlider* taper_h_slider;
QCheckBox* hard_top_check;
QCheckBox* hard_bottom_check;
AdvancedTab* advanced_rect_tab;
QTabWidget* my_tab_widget;
QWidget * advanced_img_tab;
QWidget * advanced_transform_tab;
QWidget * advanced_vertex_tab;
QWidget * advanced_text_tab; ///< pannello dei TEXT stick; costruito nel ctor di Widget
std::function<void(StickData *)> refresh_text_panel; ///< vedi uiItems.h
std::function<void(StickData *)> refresh_transform_panel; ///< vedi uiItems.h
QWidget * advanced_vector_tab = nullptr; ///< VECTOR panel, built by Widget::BuildVectorPanel()
std::function<void(StickData *)> refresh_vector_panel; ///< see uiItems.h
QWidget * advanced_draw_tab; ///< freehand draw-mode panel (layers, tool options); built in Widget's ctor
std::function<void(StickData *)> refresh_freehand_panel; ///< see uiItems.h
QWidget * advanced_ik_tab;
QCheckBox * ik_active_check;
QCheckBox * ik_independent_check;
QCheckBox * ik_stop_check;
QCheckBox * ik_reverse_bend_check;
QWidget * library_tab;
QWidget * variations_tab;
QWidget * vertex_width_row;
QSlider * vertex_width_slider;
QSlider * vertex_curve_slider;
AdvancedLineWidget *advanced_line_tab;
AdvancedCircleWidget *advanced_circle_tab;
AdvancedTaperWidget * advanced_taper_tab;
QSlider*  circle_squash_slider;
QSpinBox * circle_squash_spinbox;
// frame_copy_buffer è diventato un membro privato di Widget (widget.h), ed è una LISTA:
// si copiano N frame contigui in un colpo

namespace {
/**
 * @brief What a layer section (BuildLayerSection()) does to the layers of one stick type: VECTOR
 *        shapes or FREEHAND raster layers. Every edit is a MyView method; the section only maps
 *        rows to indices. @c Layer has name, visible, depth_offset, mask, mask_inverted, NO_MASK.
 */
template <typename Layer>
struct LayerPanelOps {
    QString noun;                                        ///< "shape" / "layer", for the tooltips
    std::function<StickData*()> stick;                   ///< the stick the panel edits now, or nullptr
    std::function<QList<Layer>*(StickData*)> layers;     ///< its layer list
    std::function<double(const StickData*, int)> depth;  ///< a layer's frame-wide depth
    std::function<QIcon(const StickData*, int)> icon;    ///< a row's 32 px thumbnail
    std::function<int(StickData*)> current;              ///< the current layer, or -1
    std::function<void(int)> set_current;                ///< a row became current (not an undo step)
    std::function<void()> add;                           ///< empty: no "New" button
    std::function<void(int, bool)> set_visible;
    std::function<void(int, const QString &)> rename;
    std::function<void(int, int)> move;
    std::function<void(QList<int>)> remove;
    std::function<void(QList<int>)> copy;
    std::function<QString()> paste;                      ///< why nothing was pasted, or empty
    std::function<void(QList<int>, bool)> flip;
    std::function<void(int, int, bool)> set_mask;
    std::function<void(bool)> set_depth_enabled;
    std::function<void(QList<int>, double)> set_depth;
    std::function<void()> reset_depths;
    QString name;                                        ///< objectName prefix of the section's widgets (samctl)
};

/**
 * @brief Builds the layer list, its buttons, the mask row and the per-layer depth controls into
 *        @p col, for the stick type @p ops describes. The rows list the top layer first, as a
 *        layer panel does, so row r is layer count-1-r.
 * @param sync the flag that is true while the rows are rebuilt (the list's signals are echoes then).
 * @return the refresh: rebuilds the rows, the mask row and the depth controls from a stick.
 *
 * Shared by the vector panel and the freehand draw panel, so both behave the same.
 */
template <typename Layer>
std::function<void(StickData *)> BuildLayerSection(QWidget *tab, QVBoxLayout *col,
                                                   const LayerPanelOps<Layer> &ops, bool *sync)
{
    const QString noun = ops.noun;
    QListWidget *layers = new QListWidget(tab);
    layers->setSelectionMode(QAbstractItemView::ExtendedSelection);
    layers->setIconSize(QSize(32, 32));
    layers->setToolTip(Widget::tr("%1 layers, front first. Checked = visible; double-click to rename.")
                       .arg(noun.left(1).toUpper() + noun.mid(1)));
    col->addWidget(layers, 1);
    auto icon_button = [tab](const char *icon, const QString &text, const QString &tip){
        return NewIconButton(tab, QIcon(icon), text, tip);
    };
    QToolButton *new_btn = ops.add ? icon_button(":/resources/drawimg_00001.png", Widget::tr("New"),
        Widget::tr("Add an empty %1 above the current one").arg(noun)) : nullptr;
    QToolButton *up_btn = icon_button(":/resources/singletopstick_00001.png", Widget::tr("Up"),
        Widget::tr("Move the %1 one step towards the front").arg(noun));
    QToolButton *down_btn = icon_button(":/resources/singlebottomstick_00001.png", Widget::tr("Down"),
        Widget::tr("Move the %1 one step towards the back").arg(noun));
    QToolButton *delete_btn = icon_button(":/resources/removeimg_00001.png", Widget::tr("Delete"),
        Widget::tr("Delete the selected %1s").arg(noun));
    QToolButton *copy_btn = icon_button(":/resources/stick_copy_00001.png", Widget::tr("Copy"),
        Widget::tr("Copy the selected %1s, to paste them into any stick of this kind").arg(noun));
    QToolButton *paste_btn = icon_button(":/resources/stick_paste_00001.png", Widget::tr("Paste"),
        Widget::tr("Paste the copied %1s on top of this stick's, where they were drawn").arg(noun));
    QToolButton *flip_h_btn = icon_button(":/resources/36_flip_h_00001.png", Widget::tr("Flip H"),
        Widget::tr("Flip the selected %1s horizontally (left to right), together").arg(noun));
    QToolButton *flip_v_btn = icon_button(":/resources/36_flip_v_00001.png", Widget::tr("Flip V"),
        Widget::tr("Flip the selected %1s vertically (top to bottom), together").arg(noun));
    layers->setObjectName(ops.name + "LayerList");
    if(new_btn != nullptr)
        new_btn->setObjectName(ops.name + "LayerNewBtn");
    up_btn->setObjectName(ops.name + "LayerUpBtn");
    down_btn->setObjectName(ops.name + "LayerDownBtn");
    delete_btn->setObjectName(ops.name + "LayerDeleteBtn");
    copy_btn->setObjectName(ops.name + "LayerCopyBtn");
    paste_btn->setObjectName(ops.name + "LayerPasteBtn");
    flip_h_btn->setObjectName(ops.name + "LayerFlipHBtn");
    flip_v_btn->setObjectName(ops.name + "LayerFlipVBtn");
    QHBoxLayout *layer_buttons = new QHBoxLayout();
    layer_buttons->setSpacing(1);
    for(QToolButton *b : { new_btn, delete_btn, up_btn, down_btn, copy_btn, paste_btn, flip_h_btn, flip_v_btn })
        if(b != nullptr)
            layer_buttons->addWidget(b);
    layer_buttons->addStretch();
    col->addLayout(layer_buttons);

    // the current layer's mask: another layer of this stick, front first like the rows
    QComboBox *mask_combo = new QComboBox(tab);
    mask_combo->setToolTip(Widget::tr("Mask of the selected %1: where the mask %1 is, this %1 turns "
                                      "transparent, as much as the mask is opaque. A hidden %1 still masks.\n"
                                      "Greyed out: %1s that this one already masks, directly or through other masks.").arg(noun));
    mask_combo->setObjectName(ops.name + "LayerMaskCombo");
    QCheckBox *mask_invert = new QCheckBox(Widget::tr("Invert"), tab);
    mask_invert->setObjectName(ops.name + "LayerMaskInvertCheck");
    mask_invert->setToolTip(Widget::tr("Show the %1 only where the mask is, instead of everywhere else").arg(noun));
    QHBoxLayout *mask_row = new QHBoxLayout();
    mask_row->addWidget(new QLabel(Widget::tr("Mask"), tab));
    mask_row->addWidget(mask_combo, 1);
    mask_row->addWidget(mask_invert);
    col->addLayout(mask_row);

    // per-layer depth. Off (the default) the layers are drawn in layer order at the stick's depth;
    // on, a layer can be given a depth of its own. The slider and spin box have the range and
    // resolution of the stick Depth tab's (depthSlider/depthSpinbox in widget.ui) and, like those,
    // only hold a value: nothing changes until "Set depth" is pressed.
    QCheckBox *depth_check = new QCheckBox(Widget::tr("Own depth per %1").arg(noun), tab);
    depth_check->setToolTip(Widget::tr("Off: the %1s are drawn in layer order, at the stick's depth.\n"
                                       "On: each %1 can have its own depth, in front of or behind other sticks.").arg(noun));
    QSlider *depth_slider = new QSlider(Qt::Horizontal, tab);
    depth_slider->setRange(0, 9999);
    QDoubleSpinBox *depth_spin = new QDoubleSpinBox(tab);
    depth_spin->setDecimals(2);
    depth_spin->setSingleStep(0.01);
    QToolButton *set_depth_btn = icon_button(":/resources/stickdepth_00001.png", Widget::tr("Set depth"),
        Widget::tr("Set depth: give the selected %1s this depth").arg(noun));
    QToolButton *reset_depth_btn = icon_button(":/resources/36_depth_reset_00001.png", Widget::tr("Reset depths"),
        Widget::tr("Reset depths: put every %1 back at the stick's depth, so the layer order decides again").arg(noun));
    depth_check->setObjectName(ops.name + "LayerDepthCheck");
    depth_slider->setObjectName(ops.name + "LayerDepthSlider");
    depth_spin->setObjectName(ops.name + "LayerDepthSpin");
    set_depth_btn->setObjectName(ops.name + "LayerSetDepthBtn");
    reset_depth_btn->setObjectName(ops.name + "LayerResetDepthsBtn");
    const QList<QWidget*> depth_controls = { depth_slider, depth_spin, set_depth_btn, reset_depth_btn };
    for(QWidget *control : depth_controls)
        control->setEnabled(false);
    QHBoxLayout *depth_value_row = new QHBoxLayout();
    depth_value_row->addWidget(depth_slider, 1);
    depth_value_row->addWidget(depth_spin);
    depth_value_row->addWidget(set_depth_btn);
    depth_value_row->addWidget(reset_depth_btn);
    col->addWidget(depth_check);
    col->addLayout(depth_value_row);
    // the slider is integer-stepped, the depth has two decimals: x100, as in the Depth tab
    QObject::connect(depth_slider, &QSlider::valueChanged, tab, [depth_spin](int value){
        depth_spin->setValue(value / 100.0);
    });
    QObject::connect(depth_spin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), tab, [depth_slider](double value){
        depth_slider->setValue(qRound(value * 100));
    });

    auto layer_of = [](QListWidgetItem *item){ return item->data(Qt::UserRole).toInt(); };
    auto selected_layers = [layers, layer_of]{
        QList<int> indices;
        for(QListWidgetItem *item : layers->selectedItems())
            indices << layer_of(item);
        return indices;
    };

    // the mask selector echoes the current layer; refilled with the rows and whenever another
    // layer becomes current
    auto refresh_mask = [ops, sync, mask_combo, mask_invert](StickData *cs){
        const bool was_sync = *sync;
        *sync = true;
        mask_combo->clear();
        QList<Layer> *list = cs != nullptr ? ops.layers(cs) : nullptr;
        const int current = list != nullptr ? ops.current(cs) : -1;
        mask_combo->setEnabled(current >= 0);
        mask_invert->setEnabled(current >= 0 && (*list)[current].mask >= 0);
        mask_invert->setChecked(current >= 0 && (*list)[current].mask_inverted);
        if(current >= 0){
            mask_combo->addItem(Widget::tr("None"), Layer::NO_MASK);
            QStandardItemModel *model = qobject_cast<QStandardItemModel*>(mask_combo->model());
            for(int i = list->size() - 1; i >= 0; i--){
                if(i == current)
                    continue;
                mask_combo->addItem((*list)[i].name, i);
                // a layer already masked by the current one, through any chain, would close a loop
                model->item(mask_combo->count() - 1)->setEnabled(!MaskChainReaches(*list, i, current));
            }
            mask_combo->setCurrentIndex(qMax(0, mask_combo->findData((*list)[current].mask)));
        }
        *sync = was_sync;
    };

    auto refresh = [ops, sync, layers, depth_check, depth_controls, depth_spin, refresh_mask](StickData *cs){
        *sync = true;
        layers->clear();
        QList<Layer> *list = cs != nullptr ? ops.layers(cs) : nullptr;
        const bool own_depth = list != nullptr && cs->vector_depth_enabled;
        depth_check->setChecked(own_depth);
        for(QWidget *control : depth_controls)
            control->setEnabled(own_depth);
        if(list != nullptr){
            for(int i = list->size() - 1; i >= 0; i--){
                const Layer &layer = (*list)[i];
                QListWidgetItem *item = new QListWidgetItem(ops.icon(cs, i), layer.name, layers);
                item->setData(Qt::UserRole, i);
                item->setFlags(item->flags() | Qt::ItemIsEditable | Qt::ItemIsUserCheckable);
                item->setCheckState(layer.visible ? Qt::Checked : Qt::Unchecked);
                QStringList tip;
                if(own_depth)
                    tip << Widget::tr("Depth %1").arg(ops.depth(cs, i), 0, 'f', 2);
                if(layer.mask >= 0)
                    tip << (layer.mask_inverted ? Widget::tr("Shown only inside %1") : Widget::tr("Masked by %1"))
                               .arg((*list)[layer.mask].name);
                if(!tip.isEmpty())
                    item->setToolTip(tip.join('\n'));
            }
            const int current = ops.current(cs);
            if(current >= 0){
                layers->setCurrentRow(list->size() - 1 - current);
                if(own_depth)
                    depth_spin->setValue(ops.depth(cs, current));
            }
        }
        refresh_mask(cs);
        *sync = false;
    };

    QObject::connect(layers, &QListWidget::currentRowChanged, tab, [ops, sync, layers, layer_of, depth_spin, refresh_mask](int){
        if(*sync || layers->currentItem() == nullptr)
            return;
        ops.set_current(layer_of(layers->currentItem()));
        StickData *cs = ops.stick();
        if(cs != nullptr && cs->vector_depth_enabled) // the depth follows, when layers have their own
            depth_spin->setValue(ops.depth(cs, layer_of(layers->currentItem())));
        refresh_mask(cs); // and the mask selector
    });
    // both controls send the pair, so one edit is one undo step whichever was touched
    auto apply_mask = [ops, sync, mask_combo, mask_invert]{
        StickData *cs = ops.stick();
        if(!*sync && cs != nullptr)
            ops.set_mask(ops.current(cs), mask_combo->currentData().toInt(), mask_invert->isChecked());
    };
    QObject::connect(mask_combo, QOverload<int>::of(&QComboBox::currentIndexChanged), tab, apply_mask);
    QObject::connect(mask_invert, &QCheckBox::toggled, tab, apply_mask);
    QObject::connect(depth_check, &QCheckBox::toggled, tab, [ops, sync](bool on){
        if(!*sync)
            ops.set_depth_enabled(on); // the controls are enabled by the refresh it announces
    });
    QObject::connect(set_depth_btn, &QToolButton::clicked, tab, [ops, selected_layers, depth_spin]{
        ops.set_depth(selected_layers(), depth_spin->value());
    });
    QObject::connect(reset_depth_btn, &QToolButton::clicked, tab, [ops]{ ops.reset_depths(); });
    QObject::connect(layers, &QListWidget::itemChanged, tab, [ops, sync, layer_of](QListWidgetItem *item){
        if(*sync)
            return;
        StickData *cs = ops.stick();
        QList<Layer> *list = cs != nullptr ? ops.layers(cs) : nullptr;
        const int i = layer_of(item);
        if(list == nullptr || i < 0 || i >= list->size())
            return;
        const bool visible = item->checkState() == Qt::Checked;
        if(visible != (*list)[i].visible)
            ops.set_visible(i, visible);
        else if(item->text() != (*list)[i].name)
            ops.rename(i, item->text());
    });
    if(new_btn != nullptr)
        QObject::connect(new_btn, &QToolButton::clicked, tab, [ops]{ ops.add(); });
    QObject::connect(up_btn, &QToolButton::clicked, tab, [ops, layers, layer_of]{
        if(layers->currentItem() != nullptr)
            ops.move(layer_of(layers->currentItem()), +1);
    });
    QObject::connect(down_btn, &QToolButton::clicked, tab, [ops, layers, layer_of]{
        if(layers->currentItem() != nullptr)
            ops.move(layer_of(layers->currentItem()), -1);
    });
    QObject::connect(delete_btn, &QToolButton::clicked, tab, [ops, selected_layers]{ ops.remove(selected_layers()); });
    QObject::connect(copy_btn, &QToolButton::clicked, tab, [ops, selected_layers]{ ops.copy(selected_layers()); });
    QObject::connect(flip_h_btn, &QToolButton::clicked, tab, [ops, selected_layers]{ ops.flip(selected_layers(), true); });
    QObject::connect(flip_v_btn, &QToolButton::clicked, tab, [ops, selected_layers]{ ops.flip(selected_layers(), false); });
    QObject::connect(paste_btn, &QToolButton::clicked, tab, [ops, tab, noun]{
        const QString why = ops.paste();
        if(!why.isEmpty())
            QMessageBox::warning(tab, Widget::tr("Paste %1s").arg(noun), why);
    });
    return refresh;
}

/// @brief A FREEHAND layer's 32 px row thumbnail: the stick's grid scaled to fit and centred, the
///        layer's pixels in their place on it (a layer covers only its own rectangle of the grid).
QIcon FreehandLayerIcon(const StickData *stick, int index)
{
    QPixmap pm(32, 32);
    pm.fill(Qt::transparent);
    const FreehandLayer &layer = stick->freehand_layers.at(index);
    const QSize grid = stick->FreehandGrid();
    if(!layer.image.isNull() && !grid.isEmpty()){
        const double s = qMin(32.0 / grid.width(), 32.0 / grid.height());
        const QPointF corner((32 - grid.width() * s) / 2, (32 - grid.height() * s) / 2);
        const QRectF rect(corner + QPointF(layer.origin) * s, QSizeF(layer.image.size()) * s);
        const QSize fitted_size(qMax(1, qRound(rect.width())), qMax(1, qRound(rect.height())));
        const QImage fitted = layer.image.scaled(fitted_size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        QPainter p(&pm);
        p.drawImage(rect.topLeft(), fitted);
    }
    return QIcon(pm);
}
} // namespace


//----------------------
qint32 W                   = DEFAULTWIDTH;
qint32 H                   = DEFAULTHEIGHT;
int FPS                 = DEFAULTFPS;
int handle_size          = DEFAULTHANDLES;
int auto_save_interval    = DEFAULTAUTOSAVE;
// sliderFlags è diventato un membro privato di Widget (widget.h): solo gli slot di
// questa classe lo toccano, non c'era motivo che fosse un globale a livello di file;
// play_back è diventato un membro di MyView (la classe che lo legge in MoveToFrame)
float zoom_lvl               = 1;
bool  first_time_opened       = false;
QImage * image_draw_buffer;
QString FFMPEGPath = "";
/**
 * @details Wires every global widget-pointer alias (uiItems.h) to its Designer-managed
 * `ui->` counterpart, builds the canvas (`scene`/`view`) and the four advanced-property
 * tabs, then loads (or creates, on first run) the default library and config.json.
 */
/// Draw panel button-group id of morph tool VT_MORPH_x: MORPH_TOOL_ID + VT_MORPH_x, above every DrawTool.
static constexpr int MORPH_TOOL_ID = 100;

/// @details One checkable 42x42 tool button of the draw and vector palettes, its 36x36 icon shown 1:1.
static QToolButton *NewToolButton(QWidget *parent, const QIcon &icon, const QString &tip)
{
    QToolButton *b = NewIconButton(parent, icon, QString(), tip, ToolPalette::BUTTON);
    b->setCheckable(true);
    return b;
}

/// @details A tool added to a palette after its first buttons (draw: wand, smudge, blur, magnet, burn, dodge,
/// sponge, morph; vector: magnet, smudge): the button <name>Btn in the next free cell.
static QToolButton *AddToolButton(ToolPalette *palette, QButtonGroup *group, const QString &name,
                                  const char *icon, const QString &tip, int id)
{
    QToolButton *b = NewToolButton(palette, QIcon(icon), tip);
    b->setObjectName(name + "Btn");
    group->addButton(b, id);
    palette->AddTool(b);
    return b;
}

/// @details AddToolButton() plus the tool's hidden option row <name>Options at the top of the panel (@p col).
/// Callers create these AFTER every other child of the panel, so the samctl Class[i] addresses of the older
/// unnamed widgets don't shift (ControlServer::PathOf() counts siblings in creation order).
static QWidget *AddToolWithOptions(QWidget *panel, ToolPalette *palette, QButtonGroup *group,
                                   QVBoxLayout *col, const QString &name, const char *icon,
                                   const QString &tip, int id)
{
    AddToolButton(palette, group, name, icon, tip, id);
    QWidget *row = new QWidget(panel);
    row->setObjectName(name + "Options");
    (new QHBoxLayout(row))->setContentsMargins(0, 0, 0, 0);
    row->hide();
    col->insertWidget(0, row);
    return row;
}

/// @details The palettes stand outside the tabs, but a tool's options are in its stick type's tab: using the
/// tool brings that tab up. It can be missing (selecting through the layer list doesn't call UpdateTab()).
static void ShowToolOptions(Animation *animation, QWidget *tab, int stick_type)
{
    if(my_tab_widget->indexOf(tab) < 0){
        animation->UpdateTab(stick_type);
        animation->UpdateSliders(); // fills the panel from the selected stick
    }
    my_tab_widget->setCurrentWidget(tab);
}

/// @details A tool's option row (draw and vector panels, shown only while the tool is active) is a
/// row of these: a label and a spin box that shows and writes one int of MyView's tool state.
static QSpinBox *AddOptionSpin(QWidget *row, const char *name, const QString &label, int min, int max,
                               int *value, const QString &tip, const QString &suffix = QString())
{
    row->layout()->addWidget(new QLabel(label, row));
    QSpinBox *spin = new QSpinBox(row);
    spin->setObjectName(name);
    spin->setRange(min, max);
    spin->setSuffix(suffix);
    spin->setValue(*value);
    spin->setToolTip(tip);
    row->layout()->addWidget(spin);
    QObject::connect(spin, QOverload<int>::of(&QSpinBox::valueChanged), spin, [value](int v){ *value = v; });
    return spin;
}

/// @details The combo-box twin of AddOptionSpin() for a tool option that picks one of a few
/// int-valued modes (item data written to @p value on change).
static QComboBox *AddOptionCombo(QWidget *row, const char *name, const QString &label,
                                 const QList<QPair<QString, int>> &items, int *value, const QString &tip)
{
    row->layout()->addWidget(new QLabel(label, row));
    QComboBox *combo = new QComboBox(row);
    combo->setObjectName(name);
    for(const QPair<QString, int> &item : items)
        combo->addItem(item.first, item.second);
    combo->setCurrentIndex(qMax(0, combo->findData(*value)));
    combo->setToolTip(tip);
    row->layout()->addWidget(combo);
    QObject::connect(combo, QOverload<int>::of(&QComboBox::currentIndexChanged), combo,
                     [combo, value](int){ *value = combo->currentData().toInt(); });
    return combo;
}

Widget::Widget(QWidget *parent)
    : QWidget(parent)
    , ui(new Ui::Widget)
{
    ui->setupUi(this);
    my_ui = ui;
    //crea la scena virtuale
    advanced_img_tab = ui->advancedTab;
    advanced_line_tab = new AdvancedLineWidget();
    advanced_circle_tab = new AdvancedCircleWidget();
    advanced_taper_tab = new AdvancedTaperWidget();
    my_tab_widget = ui->toolsTabWidget;
    library_tab = ui->libraryTab;
    variations_tab = ui->variationsTab;
    ui->toolsTabWidget->setCurrentWidget(ui->drawingTab);
    my_stick_figure_widget_list = ui->stickLayerView;
    my_library_list_widget = ui->libraryList;
    my_current_library_widget = ui->currentLibrary;
    my_frame_widget_list = ui->frameListWidget;
    // shift+clic seleziona un BLOCCO contiguo di frame (copia/incolla e cancellazione
    // multipla): la modalità nativa di Qt è tutto quello che serve, e a differenza di
    // ExtendedSelection non permette selezioni sparse, che nessuna di quelle operazioni
    // saprebbe trattare come un blocco
    my_frame_widget_list->setSelectionMode(QAbstractItemView::ContiguousSelection);
    onion_skin_sb = ui->onionSkinSpinBox;
    stick_figure_name_text = ui->stickFigureNameText;
    fps_spin_box = ui->fpsSpinBox;
    img_h_offset_slider = ui->imgHOffsetSlider;
    img_h_offset_spinbox = ui->imgHOffsetSpinbox;
    img_v_offset_slider = ui->imgVOfsetSlider;
    img_v_offset_spinbox = ui->imgVOffsetSpinbox;
    img_width_slider = ui->imgWSlider;
    img_width_spinbox = ui->imgWidthSpinbox;
    img_height_slider = ui->imgHSlider;
    img_height_spinbox = ui->imgHeightSpinbox;
    img_rotation_slider = ui->imgRotationSlider;
    img_rotation_spinbox = ui->imgRotationSpinbox;
    elongate_spinbox = ui->elongateSpinbox;
    pen_opacity_slider = ui->penOpacitySlider;
    pen_opacity_spinbox = ui->penOpacitySpinbox;
    brush_opacity_slider = ui->fillOpacitySlider;
    brush_opacity_spinbox = ui->fillOpacitySpinbox;
    stick_figure_scale_spinbox = ui->stickFigureScaleSpinbox;
    stick_figure_rotation_spinbox = ui->stickFigureRotationSpinbox;
    depth_spinbox = ui->depthSpinbox;
    depth_slider = ui->depthSlider;
    advanced_rect_tab = new AdvancedTab();

    // ---- "Stick Transform" panel (every stick type): offset, scale and rotation used to be the --
    // ---- group at the top of the image panel, and these are those very widgets, re-parented ---
    // ---- rather than rebuilt, so the on_img*_valueChanged() slots the .ui auto-connects stay ---
    // It has its own QScrollArea for the image panel's reason: a QTabWidget is as tall as its
    // tallest page, and the group is a fixed 400 px.
    advanced_transform_tab = new QWidget();
    {
        QVBoxLayout *col = new QVBoxLayout(advanced_transform_tab);
        col->setContentsMargins(0, 0, 0, 0);
        // Local and Global: the same controls on either of the stick's two parameter sets
        // (StickData::local_xf / global_xf). A bar with no pages instead of two pages of
        // duplicated controls, so the slots the .ui auto-connects stay one per control
        transform_mode_bar = new QTabBar(advanced_transform_tab);
        transform_mode_bar->setObjectName("transformModeBar");
        transform_mode_bar->addTab(tr("Local"));
        transform_mode_bar->addTab(tr("Global"));
        transform_mode_bar->setTabToolTip(0, tr("Moves this stick's shape only"));
        transform_mode_bar->setTabToolTip(1, tr("Moves this stick's shape and all of its "
                                                "children's, about this stick's joint"));
        col->addWidget(transform_mode_bar);
        QScrollArea *scroll = new QScrollArea(advanced_transform_tab);
        scroll->setWidgetResizable(true);
        scroll->setWidget(ui->groupBox_5); // re-parents, which takes it out of the image panel
        col->addWidget(scroll, 1);
        QHBoxLayout *flips = new QHBoxLayout();
        flip_h_check = new QCheckBox(tr("Flip horizontal"), advanced_transform_tab);
        flip_v_check = new QCheckBox(tr("Flip vertical"), advanced_transform_tab);
        flip_h_check->setObjectName("transformFlipHCheck");
        flip_v_check->setObjectName("transformFlipVCheck");
        flip_h_check->setToolTip(tr("Mirror across the stick"));
        flip_v_check->setToolTip(tr("Mirror along the stick"));
        flips->addWidget(flip_h_check);
        flips->addWidget(flip_v_check);
        col->addLayout(flips);
        QPushButton *reset_btn = new QPushButton(tr("Reset transform"), advanced_transform_tab);
        reset_btn->setObjectName("transformResetBtn");
        reset_btn->setToolTip(tr("Puts back this stick's Local (or Global, whichever is shown) "
                                 "transform: no offset, rotation, scale or flip"));
        col->addWidget(reset_btn);
        connect(reset_btn, &QPushButton::clicked, this, [this]{ ResetTransform(); });

        refresh_transform_panel = [this](StickData *cs){
            const StickXf &xf = EditedXf(cs);
            // echoed with signals muted: re-aligning the controls to the selected stick would
            // otherwise pass for a user edit and push an empty undo step
            auto echo = [](QSlider *slider, QSpinBox *box, int value){
                QSignalBlocker mute_slider(slider), mute_box(box);
                slider->setValue(value);
                box->setValue(value);
            };
            // the inverse of SliderScale()
            auto scale_to_slider = [](qreal s){ return qRound(s >= 1 ? 10*(s-1) : -10*(1/s-1)); };
            echo(img_h_offset_slider, img_h_offset_spinbox, qRound(xf.offset.x()));
            echo(img_v_offset_slider, img_v_offset_spinbox, qRound(xf.offset.y()));
            echo(img_width_slider, img_width_spinbox, scale_to_slider(xf.scale.x()));
            echo(img_height_slider, img_height_spinbox, scale_to_slider(xf.scale.y()));
            echo(img_rotation_slider, img_rotation_spinbox, qRound(xf.angle));
            QSignalBlocker mute_h(flip_h_check), mute_v(flip_v_check);
            flip_h_check->setChecked(xf.flip_h);
            flip_v_check->setChecked(xf.flip_v);
        };
        connect(transform_mode_bar, &QTabBar::currentChanged, this, [this](int index){
            view->displace_global = (index == 1); // the displace tool edits the set the tab shows
            StickData *cs = view->my_animation->CurrentFrame()->CurrentStick();
            if(cs != nullptr)
                refresh_transform_panel(cs);
        });
        connect(flip_h_check, &QCheckBox::toggled, this, [this](bool on){ SetTransformFlip(true, on); });
        connect(flip_v_check, &QCheckBox::toggled, this, [this](bool on){ SetTransformFlip(false, on); });
    }

    // ---- pannello "vertici" per POLYGON/MULTILINE (costruito in codice: due sole ----
    // ---- righe slider, un .ui dedicato sarebbe stato più ingombrante del codice) ----
    // Larghezza (solo MULTILINE, la riga si nasconde per i POLYGON) e curvatura degli
    // spigoli (entrambi i tipi); agiscono sui vertici selezionati con Ctrl(+Shift).
    advanced_vertex_tab = new QWidget();
    {
        QVBoxLayout *rows = new QVBoxLayout(advanced_vertex_tab);
        // vertex_width_row raccoglie le righe solo-MULTILINE (larghezza e giunto): una sola
        // cosa da nascondere per i POLYGON (Animation::UpdateTab())
        vertex_width_row = new QWidget(advanced_vertex_tab);
        QVBoxLayout *multiline_rows = new QVBoxLayout(vertex_width_row);
        multiline_rows->setContentsMargins(0, 0, 0, 0);
        QWidget *width_line = new QWidget(vertex_width_row);
        QHBoxLayout *width_row_layout = new QHBoxLayout(width_line);
        width_row_layout->setContentsMargins(0, 0, 0, 0);
        width_row_layout->addWidget(new QLabel(tr("Vertex width"), width_line));
        vertex_width_slider = new QSlider(Qt::Horizontal, width_line);
        vertex_width_slider->setRange(0, W);
        QSpinBox *width_spin = new QSpinBox(width_line);
        width_spin->setRange(0, W);
        vertex_width_slider->setObjectName("vertexWidthSlider");
        width_spin->setObjectName("vertexWidthSpin");
        width_row_layout->addWidget(vertex_width_slider, 1);
        width_row_layout->addWidget(width_spin);
        multiline_rows->addWidget(width_line);
        // giunto/estremità dei vertici: quello dei prossimi vertici disegnati E dei vertici
        // selezionati con Ctrl (MyView::SetVertexCap()); i vertici di un ramo nascono tondi
        QWidget *cap_line = new QWidget(vertex_width_row);
        QHBoxLayout *cap_row_layout = new QHBoxLayout(cap_line);
        cap_row_layout->setContentsMargins(0, 0, 0, 0);
        cap_row_layout->addWidget(new QLabel(tr("Vertex cap"), cap_line));
        QComboBox *cap_combo = new QComboBox(cap_line);
        cap_combo->setObjectName("vertexCapCombo");
        cap_combo->addItem(tr("Sharp"), int(StickData::CAP_SHARP));
        cap_combo->addItem(tr("Round"), int(StickData::CAP_ROUND));
        cap_combo->addItem(tr("Bevel"), int(StickData::CAP_BEVEL));
        // lo stesso default di MyView::my_vertex_cap (la view qui non esiste ancora), scelto
        // prima del connect così non lo rimanda indietro
        cap_combo->setCurrentIndex(cap_combo->findData(int(StickData::CAP_ROUND)));
        cap_combo->setToolTip(tr("How the vertices you draw next end or turn a corner; also "
                                 "applied to the vertices selected with {editPoints}. Branch vertices "
                                 "are always drawn round, so forks never spike."));
        cap_row_layout->addWidget(cap_combo, 1);
        multiline_rows->addWidget(cap_line);
        connect(cap_combo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                [this, cap_combo](int){ view->SetVertexCap(cap_combo->currentData().toInt()); });
        rows->addWidget(vertex_width_row);

        QWidget *curve_row = new QWidget(advanced_vertex_tab);
        QHBoxLayout *curve_row_layout = new QHBoxLayout(curve_row);
        curve_row_layout->setContentsMargins(0, 0, 0, 0);
        curve_row_layout->addWidget(new QLabel(tr("Corner curvature"), curve_row));
        vertex_curve_slider = new QSlider(Qt::Horizontal, curve_row);
        vertex_curve_slider->setRange(0, 100); // percento: 0 = spigolo vivo, 100 = curvatura 1.0
        QSpinBox *curve_spin = new QSpinBox(curve_row);
        curve_spin->setRange(0, 100);
        vertex_curve_slider->setObjectName("vertexCurveSlider");
        curve_spin->setObjectName("vertexCurveSpin");
        curve_row_layout->addWidget(vertex_curve_slider, 1);
        curve_row_layout->addWidget(curve_spin);
        rows->addWidget(curve_row);
        rows->addStretch(1);

        // gli spinbox rispecchiano gli slider (stesso schema degli altri pannelli)
        connect(width_spin, QOverload<int>::of(&QSpinBox::valueChanged),
                vertex_width_slider, &QSlider::setValue);
        connect(curve_spin, QOverload<int>::of(&QSpinBox::valueChanged),
                vertex_curve_slider, &QSlider::setValue);
        connect(vertex_width_slider, &QSlider::valueChanged, this, [this, width_spin](int value){
            width_spin->setValue(value);
            StickData *cs = view->my_animation->CurrentFrame()->CurrentStick();
            if(cs == nullptr || cs->stick_type != StickData::MULTILINE
                    || !cs->view || cs->view->selected_vertices.isEmpty())
                return;
            if(!sliderFlags.vertexWidth){ // un drag = un solo snapshot di undo
                view->StoreUndo(CMD_SIMPLE);
                sliderFlags.vertexWidth = true;
            }
            for(int idx : cs->view->selected_vertices){
                if(idx >= 0 && idx < cs->vertex_widths.length())
                    cs->vertex_widths[idx] = value;
            }
            view->my_animation->CurrentFrame()->CurrentStickFigure()->Refresh();
        });
        connect(vertex_width_slider, &QSlider::sliderReleased, this, [this](){
            sliderFlags.vertexWidth = false;
            view->my_animation->current_frame->UpdateIcon();
        });
        connect(vertex_curve_slider, &QSlider::valueChanged, this, [this, curve_spin](int value){
            curve_spin->setValue(value);
            StickData *cs = view->my_animation->CurrentFrame()->CurrentStick();
            if(cs == nullptr || !cs->view || cs->view->selected_vertices.isEmpty())
                return;
            if(cs->stick_type != StickData::POLYGON && cs->stick_type != StickData::MULTILINE)
                return;
            if(!sliderFlags.vertexCurve){
                view->StoreUndo(CMD_SIMPLE);
                sliderFlags.vertexCurve = true;
            }
            float curvature = qBound(0.0f, value / 100.0f, 1.0f);
            for(int idx : cs->view->selected_vertices){
                // la lista può essere più corta dei vertici (file importati): allungala
                while(cs->vertex_curvatures.length() <= idx)
                    cs->vertex_curvatures.append(0.0f);
                if(idx >= 0)
                    cs->vertex_curvatures[idx] = curvature;
            }
            view->my_animation->CurrentFrame()->CurrentStickFigure()->Refresh();
        });
        connect(vertex_curve_slider, &QSlider::sliderReleased, this, [this](){
            sliderFlags.vertexCurve = false;
            view->my_animation->current_frame->UpdateIcon();
        });
    }
   // dbg_lbl = ui->debugLabel;
    CreatePaths();
    DetectLibraries();
    scene = new QGraphicsScene(this);
    //crea il pannello e collegalo alla scena
    view = new MyView(this);
    V = view;
    view->setBackgroundBrush(QBrush(QColor(Qt::darkGray)));
    scene->setBackgroundBrush(QBrush(QColor(Qt::white)));
    auto num = scene->items();
    view->setScene(scene);
    view->my_animation->scene = scene;

    // ---- "IK properties" panel: the chain's on/off toggles. Like the vertex panel
    // it is built in code; Animation::UpdateSliders() adds/removes it from
    // my_tab_widget depending on the IK role of the selected stick. ----
    advanced_ik_tab = new QWidget();
    {
        QVBoxLayout *ik_rows = new QVBoxLayout(advanced_ik_tab);
        ik_active_check = new QCheckBox(tr("Chain active"), advanced_ik_tab);
        ik_active_check->setObjectName("ikActiveCheck");
        ik_rows->addWidget(ik_active_check);
        ik_independent_check = new QCheckBox(tr("Independent end"), advanced_ik_tab);
        ik_independent_check->setObjectName("ikIndependentCheck");
        ik_independent_check->setToolTip(tr("The chain's end and its children stay in place when the master moves"));
        ik_rows->addWidget(ik_independent_check);
        ik_stop_check = new QCheckBox(tr("Stop when out of reach"), advanced_ik_tab);
        ik_stop_check->setObjectName("ikStopAtReachCheck");
        ik_stop_check->setToolTip(tr("Moving the master stops where the chain can no longer reach the independent end, instead of detaching from it"));
        ik_rows->addWidget(ik_stop_check);
        ik_reverse_bend_check = new QCheckBox(tr("Reverse bend"), advanced_ik_tab);
        ik_reverse_bend_check->setObjectName("ikReverseBendCheck");
        ik_reverse_bend_check->setToolTip(tr("Bend the chain to the other side"));
        ik_rows->addWidget(ik_reverse_bend_check);
        ik_rows->addStretch(1);
        // user toggle: turns the current stick's chain on/off (IK_TARGET_ON<->OFF).
        // The programmatic checkbox update (UpdateSliders) blocks the signal, but
        // the currently_on==checked guard makes it idempotent anyway.
        connect(ik_active_check, &QCheckBox::toggled, this, [this](bool checked){
            StickData *cs = view->my_animation->CurrentFrame()->CurrentStick();
            if(cs == nullptr) return;
            StickData *start = IkChainStart(cs);
            if(start == nullptr || start->ik_target == nullptr) return;
            StickData *target = start->ik_target;
            bool currently_on = target->ik_role != StickData::IK_TARGET_OFF;
            if(currently_on == checked) return;
            view->StoreUndo();
            ToggleIkChain(target); // an independent end snaps back and loses its independence
            view->UpdateIkOverlay();
            if(target->view) target->view->Refresh(0);
            ik_independent_check->blockSignals(true);
            ik_independent_check->setChecked(false);
            ik_independent_check->setEnabled(checked);
            ik_independent_check->blockSignals(false);
            ik_stop_check->blockSignals(true);
            ik_stop_check->setChecked(false);
            ik_stop_check->setEnabled(false);
            ik_stop_check->blockSignals(false);
        });
        // user toggle: the current stick's chain end stops (or starts again) following the
        // master; turning it off snaps the end back onto the chain (SetIkTargetIndependent())
        connect(ik_independent_check, &QCheckBox::toggled, this, [this](bool checked){
            StickData *cs = view->my_animation->CurrentFrame()->CurrentStick();
            if(cs == nullptr) return;
            StickData *start = IkChainStart(cs);
            if(start == nullptr || start->ik_target == nullptr) return;
            StickData *target = start->ik_target;
            if(target->IsIkIndependent() == checked) return;
            view->StoreUndo();
            SetIkTargetIndependent(target, checked); // turning it off drops the stop mode too
            view->UpdateIkOverlay();
            ik_stop_check->blockSignals(true);
            ik_stop_check->setChecked(false);
            ik_stop_check->setEnabled(checked);
            ik_stop_check->blockSignals(false);
        });
        // user toggle: whether a master move that takes the independent end out of the
        // chain's reach detaches it or stops there (SetIkTargetStopsMoves())
        connect(ik_stop_check, &QCheckBox::toggled, this, [this](bool checked){
            StickData *cs = view->my_animation->CurrentFrame()->CurrentStick();
            if(cs == nullptr) return;
            StickData *start = IkChainStart(cs);
            if(start == nullptr || start->ik_target == nullptr || !start->ik_target->IsIkIndependent()) return;
            if((start->ik_target->ik_role == StickData::IK_TARGET_INDEPENDENT_STOP) == checked) return;
            view->StoreUndo();
            SetIkTargetStopsMoves(start->ik_target, checked);
            view->UpdateIkOverlay();
        });
        // user toggle: the side the solver bends the current stick's chain to; an active
        // chain turns over at once (SetIkBendReversed())
        connect(ik_reverse_bend_check, &QCheckBox::toggled, this, [this](bool checked){
            StickData *cs = view->my_animation->CurrentFrame()->CurrentStick();
            if(cs == nullptr) return;
            StickData *start = IkChainStart(cs);
            if(start == nullptr || start->ik_target == nullptr) return;
            if((start->ik_role == StickData::IK_START_REVERSED) == checked) return;
            view->StoreUndo();
            SetIkBendReversed(start, checked);
            view->UpdateIkOverlay();
        });
    }

    // ---- riga "Convert to": un solo widget per tutti i pannelli avanzati, che ----------
    // ---- Animation::UpdateTab() sposta in cima a quello del tipo selezionato ------------
    {
        QWidget *row = new QWidget();
        QHBoxLayout *row_layout = new QHBoxLayout(row);
        row_layout->setContentsMargins(0, 0, 0, 0);
        row_layout->addWidget(new QLabel(tr("Convert to"), row));
        convert_type_combo = new QComboBox(row);
        convert_type_combo->setObjectName("convertTypeCombo");
        convert_type_combo->addItem(tr("Line"), StickData::LINE);
        convert_type_combo->addItem(tr("Circle"), StickData::CIRCLE);
        convert_type_combo->addItem(tr("Rectangle"), StickData::RECT);
        convert_type_combo->addItem(tr("Trapezoid"), StickData::TRAPEZOID);
        convert_type_combo->addItem(tr("Taper"), StickData::TAPER);
        convert_type_combo->addItem(tr("Polygon"), StickData::POLYGON);
        convert_type_combo->addItem(tr("Multiline"), StickData::MULTILINE);
        convert_type_combo->addItem(tr("Image"), StickData::IMAGE);
        convert_type_combo->addItem(tr("Freehand"), StickData::FREEHAND);
        convert_type_combo->addItem(tr("Text"), StickData::TEXT);
        convert_type_combo->addItem(tr("Vector"), StickData::VECTOR);
        row_layout->addWidget(convert_type_combo, 1);
        QPushButton *convert_btn = new QPushButton(tr("Convert"), row);
        convert_btn->setObjectName("convertBtn");
        row_layout->addWidget(convert_btn);
        connect(convert_btn, &QPushButton::clicked, this, [this]{
            Frame *frame = view->my_animation->CurrentFrame();
            if(frame->CurrentStickFigure() == nullptr || frame->CurrentStick() == nullptr)
                return;
            StickData *stick = frame->CurrentStick();
            int type = convert_type_combo->currentData().toInt();
            if(stick->stick_type == type)
                return;
            // ciò che il nuovo tipo deve ricevere dall'utente si chiede PRIMA: annullare
            // non deve lasciare né uno stick convertito a metà né un passo di undo vuoto
            QImage image;
            QString image_name, text;
            if(type == StickData::IMAGE && stick->stick_type != StickData::FREEHAND){ // a drawing brings its own pixels
                QString file_name = QFileDialog::getOpenFileName(this, tr("Load Image"),
                                    QString(), tr("Images (*.png *.bmp *.jpg)"));
                image = QImage(file_name);
                if(image.isNull())
                    return;
                image_name = QFileInfo(file_name).fileName();
            }
            else if(type == StickData::TEXT){
                bool confirmed = false;
                text = QInputDialog::getMultiLineText(this, tr("Text stick"), tr("Text:"),
                                                      QString(), &confirmed);
                if(!confirmed || text.isEmpty())
                    return;
            }
            view->ConvertStick(stick, type, image, image_name, text);
        });
    }

    // ---- pannello "testo" per i TEXT stick (costruito in codice come i pannelli --------
    // ---- vertici/IK/draw). Offset e rotazione NON sono qui: sono la Stick Transform, ---
    // ---- il pannello che Animation::UpdateTab() aggiunge per ogni tipo -----------------
    advanced_text_tab = new QWidget();
    {
        QVBoxLayout *col = new QVBoxLayout(advanced_text_tab);
        QTextEdit *content = new QTextEdit(advanced_text_tab);
        content->setAcceptRichText(false); // il testo è puro: la formattazione è nel QFont
        content->setMinimumHeight(80);
        col->addWidget(content, 1);

        QHBoxLayout *font_row = new QHBoxLayout();
        QFontComboBox *font_combo = new QFontComboBox(advanced_text_tab); // font installati nel sistema
        QSpinBox *size_spin = new QSpinBox(advanced_text_tab);
        size_spin->setRange(1, 400);
        size_spin->setValue(QFont().pointSize() > 0 ? QFont().pointSize() : 12);
        font_row->addWidget(font_combo, 1);
        font_row->addWidget(size_spin);
        col->addLayout(font_row);

        QHBoxLayout *style_row = new QHBoxLayout();
        QCheckBox *bold_check = new QCheckBox(tr("Bold"), advanced_text_tab);
        QCheckBox *italic_check = new QCheckBox(tr("Italic"), advanced_text_tab);
        QCheckBox *underline_check = new QCheckBox(tr("Underline"), advanced_text_tab);
        QCheckBox *strikeout_check = new QCheckBox(tr("Strikeout"), advanced_text_tab);
        style_row->addWidget(bold_check);
        style_row->addWidget(italic_check);
        style_row->addWidget(underline_check);
        style_row->addWidget(strikeout_check);
        style_row->addStretch(1);
        col->addLayout(style_row);

        QHBoxLayout *align_row = new QHBoxLayout();
        align_row->addWidget(new QLabel(tr("Justification"), advanced_text_tab));
        QComboBox *align_combo = new QComboBox(advanced_text_tab);
        align_combo->addItem(tr("Left"), int(Qt::AlignLeft));
        align_combo->addItem(tr("Center"), int(Qt::AlignHCenter));
        align_combo->addItem(tr("Right"), int(Qt::AlignRight));
        align_combo->addItem(tr("Justified"), int(Qt::AlignJustify));
        align_row->addWidget(align_combo, 1);
        col->addLayout(align_row);

        // spaziatura: verticale = interlinea (moltiplicatore), orizzontale = spaziatura fra
        // le lettere in percento (QFont::setLetterSpacing, 100 = normale)
        QHBoxLayout *spacing_row = new QHBoxLayout();
        spacing_row->addWidget(new QLabel(tr("Spacing V/H"), advanced_text_tab));
        QDoubleSpinBox *spacing_spin = new QDoubleSpinBox(advanced_text_tab);
        spacing_spin->setRange(0.5, 5.0);
        spacing_spin->setSingleStep(0.1);
        spacing_spin->setValue(1.0);
        spacing_spin->setToolTip(tr("Vertical spacing: line height multiplier"));
        QSpinBox *letter_spin = new QSpinBox(advanced_text_tab);
        letter_spin->setRange(10, 500);
        letter_spin->setSuffix(tr("%"));
        letter_spin->setValue(100);
        letter_spin->setToolTip(tr("Horizontal spacing: space between letters (100% = normal)"));
        spacing_row->addWidget(spacing_spin, 1);
        spacing_row->addWidget(letter_spin, 1);
        col->addLayout(spacing_row);

        // stretch dei glifi: orizzontale via QFont::setStretch (rientra nella riga di testo,
        // quindi cambia anche il ritorno a capo), verticale via la scala y di TextFrame()
        QHBoxLayout *stretch_row = new QHBoxLayout();
        stretch_row->addWidget(new QLabel(tr("Stretch H/V"), advanced_text_tab));
        QSpinBox *stretch_h_spin = new QSpinBox(advanced_text_tab);
        stretch_h_spin->setRange(10, 400);
        stretch_h_spin->setSuffix(tr("%"));
        stretch_h_spin->setValue(100);
        stretch_h_spin->setToolTip(tr("Horizontal glyph stretch (100% = unstretched)"));
        QSpinBox *stretch_v_spin = new QSpinBox(advanced_text_tab);
        stretch_v_spin->setRange(10, 400);
        stretch_v_spin->setSuffix(tr("%"));
        stretch_v_spin->setValue(100);
        stretch_v_spin->setToolTip(tr("Vertical glyph stretch (100% = unstretched)"));
        stretch_row->addWidget(stretch_h_spin, 1);
        stretch_row->addWidget(stretch_v_spin, 1);
        col->addLayout(stretch_row);

        QCheckBox *wrap_check = new QCheckBox(tr("Word wrap at the stick's length"), advanced_text_tab);
        wrap_check->setChecked(true);
        // samctl addresses (docs/ARCH_CLI.md)
        content->setObjectName("textContentEdit");
        font_combo->setObjectName("textFontCombo");
        size_spin->setObjectName("textSizeSpin");
        bold_check->setObjectName("textBoldCheck");
        italic_check->setObjectName("textItalicCheck");
        underline_check->setObjectName("textUnderlineCheck");
        strikeout_check->setObjectName("textStrikeoutCheck");
        align_combo->setObjectName("textAlignCombo");
        spacing_spin->setObjectName("textLineSpacingSpin");
        letter_spin->setObjectName("textLetterSpacingSpin");
        stretch_h_spin->setObjectName("textStretchHSpin");
        stretch_v_spin->setObjectName("textStretchVSpin");
        wrap_check->setObjectName("textWrapCheck");
        col->addWidget(wrap_check);

        // ogni controllo scrive sullo stick corrente; text_panel_sync distingue l'eco di
        // refresh_text_panel (selezione cambiata) dall'input dell'utente, come il
        // blockSignals della casella IK
        auto edit = [this](std::function<void(StickData *)> mutate, bool coalesce){
            if(text_panel_sync)
                return;
            StickData *cs = view->my_animation->CurrentFrame()->CurrentStick();
            if(cs == nullptr || cs->stick_type != StickData::TEXT)
                return;
            // coalesce: un'intera digitazione sullo stesso stick = un solo snapshot
            // (altrimenti ogni tasto ne spingerebbe uno); reso a zero da ogni eco
            if(!coalesce || !text_undo_taken){
                view->StoreUndo(CMD_SIMPLE);
                text_undo_taken = true;
            }
            mutate(cs);
            view->my_animation->CurrentFrame()->CurrentStickFigure()->Refresh();
            view->my_animation->current_frame->UpdateIcon();
        };
        connect(content, &QTextEdit::textChanged, this, [this, content, edit](){
            edit([content](StickData *cs){ cs->text = content->toPlainText(); }, true);
        });
        connect(font_combo, &QFontComboBox::currentFontChanged, this, [edit](const QFont &f){
            edit([f](StickData *cs){ cs->text_font.setFamily(f.family()); }, false);
        });
        connect(size_spin, QOverload<int>::of(&QSpinBox::valueChanged), this, [edit](int v){
            edit([v](StickData *cs){ cs->text_font.setPointSize(v); }, false);
        });
        connect(bold_check, &QCheckBox::toggled, this, [edit](bool on){
            edit([on](StickData *cs){ cs->text_font.setBold(on); }, false);
        });
        connect(italic_check, &QCheckBox::toggled, this, [edit](bool on){
            edit([on](StickData *cs){ cs->text_font.setItalic(on); }, false);
        });
        connect(underline_check, &QCheckBox::toggled, this, [edit](bool on){
            edit([on](StickData *cs){ cs->text_font.setUnderline(on); }, false);
        });
        connect(strikeout_check, &QCheckBox::toggled, this, [edit](bool on){
            edit([on](StickData *cs){ cs->text_font.setStrikeOut(on); }, false);
        });
        connect(letter_spin, QOverload<int>::of(&QSpinBox::valueChanged), this, [edit](int v){
            edit([v](StickData *cs){
                cs->text_font.setLetterSpacing(QFont::PercentageSpacing, v);
            }, false);
        });
        connect(stretch_h_spin, QOverload<int>::of(&QSpinBox::valueChanged), this, [edit](int v){
            edit([v](StickData *cs){ cs->text_font.setStretch(v); }, false);
        });
        connect(stretch_v_spin, QOverload<int>::of(&QSpinBox::valueChanged), this, [edit](int v){
            edit([v](StickData *cs){ cs->text_v_stretch = v; }, false);
        });
        connect(align_combo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                [edit, align_combo](int){
            int a = align_combo->currentData().toInt();
            edit([a](StickData *cs){ cs->text_align = a; }, false);
        });
        connect(spacing_spin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [edit](double v){
            edit([v](StickData *cs){ cs->text_line_spacing = float(v); }, false);
        });
        connect(wrap_check, &QCheckBox::toggled, this, [edit](bool on){
            edit([on](StickData *cs){ cs->text_word_wrap = on; }, false);
        });

        // eco: Animation::UpdateSliders() chiama questa a ogni cambio di selezione
        refresh_text_panel = [this, content, font_combo, size_spin, bold_check, italic_check,
                              underline_check, strikeout_check, align_combo, spacing_spin,
                              letter_spin, stretch_h_spin, stretch_v_spin, wrap_check](StickData *cs){
            if(cs == nullptr || cs->stick_type != StickData::TEXT)
                return;
            text_panel_sync = true;
            if(content->toPlainText() != cs->text) // preserva il cursore mentre si digita
                content->setPlainText(cs->text);
            font_combo->setCurrentFont(cs->text_font);
            size_spin->setValue(cs->text_font.pointSize() > 0 ? cs->text_font.pointSize() : 12);
            bold_check->setChecked(cs->text_font.bold());
            italic_check->setChecked(cs->text_font.italic());
            underline_check->setChecked(cs->text_font.underline());
            strikeout_check->setChecked(cs->text_font.strikeOut());
            int align_idx = align_combo->findData(cs->text_align);
            align_combo->setCurrentIndex(align_idx >= 0 ? align_idx : 0);
            spacing_spin->setValue(cs->text_line_spacing);
            // un QFont che non ha mai avuto spaziatura/stretch impostati riporta 0
            // (AnyStretch / nessuna spaziatura): mostralo come il 100% di default
            int letter = qRound(cs->text_font.letterSpacing());
            letter_spin->setValue(cs->text_font.letterSpacingType() == QFont::PercentageSpacing
                                  && letter > 0 ? letter : 100);
            stretch_h_spin->setValue(cs->text_font.stretch() > 0 ? cs->text_font.stretch() : 100);
            stretch_v_spin->setValue(cs->text_v_stretch);
            wrap_check->setChecked(cs->text_word_wrap);
            text_panel_sync = false;
            text_undo_taken = false; // altro stick (o ri-selezione): la prossima modifica apre un nuovo undo
        };
    }

    // ---- freehand "draw mode" panel: drawing tools (brush/eraser,
    // size, opacity, colour, pressure) + brush list. Built in code like the
    // vertex/IK panels; Animation::UpdateTab() inserts it when a FREEHAND
    // stick is selected. The controls write MyView's brush state directly. ----
    advanced_draw_tab = new QWidget();
    mode_tools = new QStackedWidget(this);
    mode_tools->setObjectName("modeTools");
    mode_tools->setStyleSheet("#modeTools, #drawToolPalette, #vectorToolPalette { border: none; margin: 0px; }"); // not the app sheet's frame
    // the row keeps the Draw Tools group's height, or showing the palette would move the canvas
    mode_tools->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Ignored);
    mode_tools->setMaximumHeight(ui->drawtools->maximumHeight());
    mode_tools->hide(); // until a stick with tools is selected (BottomRowSplitter::SyncModeTools())
    QHBoxLayout *draw_row = new QHBoxLayout;
    const int draw_index = ui->verticalLayout_5->indexOf(ui->drawtools);
    ui->verticalLayout_5->removeWidget(ui->drawtools);
    draw_row->addWidget(ui->drawtools);
    draw_row->addWidget(mode_tools, 1); // takes the spare width, so it stands right after the group
    ui->verticalLayout_5->insertLayout(draw_index, draw_row);
    {
        QVBoxLayout *col = new QVBoxLayout(advanced_draw_tab);

        // draw-mode tools (mutually exclusive): brush, eraser, rectangle and ellipse (Style fill and border), the
        // three pixel-selection tools (rectangle, lasso, polygon), the transform of the selected pixels and the
        // paint bucket. The QButtonGroup keeps them exclusive; every click goes to
        // MyView::SetDrawTool(), which drops the selection when switching to a stroke tool.
        // 36x36 PNGs in the palette next to the Draw Tools group; the hover/pressed/checked look comes from
        // ToolButtonStyle() (the magic wand, smudge, blur, magnet, burn, dodge, sponge and morph buttons are
        // created at the end of this block)
        ToolPalette *palette = new ToolPalette("drawToolPalette");
        mode_tools->addWidget(palette); // page 0: SyncModeTools() relies on it
        QButtonGroup *tool_group = new QButtonGroup(advanced_draw_tab);
        struct { const char *label; int id; QIcon icon; const char *name; } draw_tools[] = {
            { "Brush ({brush})", MyView::DT_BRUSH,     QIcon(":/resources/36_brush_00001.png"), "drawBrushBtn" },
            { "Eraser ({eraser})", MyView::DT_ERASER,    QIcon(":/resources/36_eraser_00001.png"), "drawEraserBtn" },
            { "Rectangle: drag a box to paint a rectangle with the current fill and border (Style column)",
              MyView::DT_RECT, QIcon(":/resources/36_rect_00001.png"), "drawRectangleBtn" }, // drawRectBtn is the RECT stick tool
            { "Ellipse: drag a box to paint an ellipse with the current fill and border (Style column)",
              MyView::DT_ELLIPSE, QIcon(":/resources/36_ellipse_00001.png"), "drawEllipseBtn" },
            { "Select",    MyView::DT_SEL_RECT,  QIcon(":/resources/36_rectangle_selection_00001.png"), "drawSelectRectBtn" },
            { "Lasso",     MyView::DT_SEL_LASSO, QIcon(":/resources/36_select_00001.png"), "drawLassoBtn" },
            { "Polygon selection: click to add vertices; double click, {finish} or a click on the first vertex closes it, {cancel} cancels",
              MyView::DT_SEL_POLY, QIcon(":/resources/36_poly_selection_00001.png"), "drawSelectPolyBtn" },
            { "Transform selected pixels", MyView::DT_TRANSFORM, QIcon(":/resources/36_transform_00001.png"), "drawTransformBtn" },
            { "Paint bucket: fill the selection or a closed area with the Style fill color",
              MyView::DT_FILL, QIcon(":/resources/36_fill_00001.png"), "drawFillBtn" } };
        for(const auto &dt : draw_tools){
            QToolButton *b = NewToolButton(palette, dt.icon, tr(dt.label));
            b->setObjectName(dt.name);
            tool_group->addButton(b, dt.id);
            palette->AddTool(b);
        }
        // the buttons show the view's sub-tool while in draw mode and none pressed outside it
        // (another toolbar tool left draw mode, even with the freehand still selected)
        auto sync_tool_buttons = [this, tool_group]{
            QAbstractButton *morph = MyView::IsMorphTool(view->vector_tool)
                                   ? tool_group->button(MORPH_TOOL_ID + view->vector_tool) : nullptr;
            if(view->draw_mode){
                tool_group->button(view->draw_tool)->setChecked(true);
            } else if(morph != nullptr){
                morph->setChecked(true);
            } else if(QAbstractButton *b = tool_group->checkedButton()){
                tool_group->setExclusive(false); // an exclusive group never unchecks its last button
                b->setChecked(false);
                tool_group->setExclusive(true);
            }
        };
        // the selected freehand, if the selection is one
        auto selected_freehand = [this]() -> StickData* {
            if(view->my_animation->current_frame == nullptr
                    || view->my_animation->CurrentFrame()->CurrentStickFigure() == nullptr)
                return nullptr;
            StickData *cs = view->my_animation->CurrentFrame()->CurrentStick();
            return cs != nullptr && cs->stick_type == StickData::FREEHAND ? cs : nullptr;
        };
        // a tool or a layer edit works at once: out of draw mode (e.g. after another toolbar
        // tool), it first enters draw mode on the selected freehand. This is the only way in:
        // Esc/Enter, another toolbar tool or another selection leave it
        auto enter_draw_mode = [this, selected_freehand]{
            if(view->draw_mode)
                return;
            if(StickData *cs = selected_freehand())
                view->EnterDrawMode(cs, true);
        };
        // EnterDrawMode() starts on the brush, so the clicked tool is set after it. The morph-rig
        // tools (ids from MORPH_TOOL_ID) work outside draw mode: they end the session instead
        connect(tool_group, &QButtonGroup::idClicked, this, [this, sync_tool_buttons, enter_draw_mode](int id){
            ShowToolOptions(view->my_animation, advanced_draw_tab, StickData::FREEHAND);
            if(id >= MORPH_TOOL_ID){
                if(view->draw_mode)
                    view->ExitDrawMode();
                view->SetVectorTool(id - MORPH_TOOL_ID);
                sync_tool_buttons();
                return;
            }
            enter_draw_mode();
            view->SetDrawTool(id);
            sync_tool_buttons();
        });
        // B and E (by default): as a click on the button, only with a freehand selected and never in the middle
        // of a drag. Typing in a text field keeps its letters (it overrides the shortcut).
        const QPair<ShortcutId, int> tool_keys[] = { { SC_BRUSH, MyView::DT_BRUSH }, { SC_ERASER, MyView::DT_ERASER } };
        for(const auto &tool_key : tool_keys){
            const int id = tool_key.second;
            QShortcut *key = new QShortcut(this);
            BindShortcut(tool_key.first, key);
            connect(key, &QShortcut::activated, this,
                    [this, tool_group, selected_freehand, id]{
                if(selected_freehand() && !view->play_back && QGuiApplication::mouseButtons() == Qt::NoButton)
                    emit tool_group->idClicked(id);
            });
        }

        // no colour control here but in the Brush tab: the brush and the bucket paint with the Style column's fill colour

        // the raster layers: the vector panel's section (BuildLayerSection()), on freehand_layers.
        // Every edit enters draw mode first and is a draw-local undo step (MyView, "Freehand layers")
        LayerPanelOps<FreehandLayer> ops;
        ops.noun = tr("layer");
        ops.name = "draw";
        ops.stick = [this, selected_freehand]{ return view->draw_mode ? view->draw_target : selected_freehand(); };
        ops.layers = [](StickData *cs){
            return cs->stick_type == StickData::FREEHAND ? &cs->freehand_layers : nullptr;
        };
        ops.depth = [](const StickData *cs, int i){ return cs->FreehandLayerDepth(i); };
        ops.icon = [](const StickData *cs, int i){ return FreehandLayerIcon(cs, i); };
        ops.current = [this](StickData *cs){
            return view->draw_mode && view->draw_target == cs ? view->draw_layer : int(cs->freehand_layers.size()) - 1;
        };
        ops.set_current = [this, enter_draw_mode](int i){ enter_draw_mode(); view->SetDrawLayer(i); };
        ops.add = [this, enter_draw_mode]{ enter_draw_mode(); view->AddFreehandLayer(); };
        ops.set_visible = [this, enter_draw_mode](int i, bool visible){ enter_draw_mode(); view->SetFreehandLayerVisible(i, visible); };
        ops.rename = [this, enter_draw_mode](int i, const QString &name){ enter_draw_mode(); view->RenameFreehandLayer(i, name); };
        ops.move = [this, enter_draw_mode](int i, int delta){ enter_draw_mode(); view->MoveFreehandLayer(i, delta); };
        ops.remove = [this, enter_draw_mode](QList<int> indices){ enter_draw_mode(); view->DeleteFreehandLayers(indices); };
        ops.copy = [this, enter_draw_mode](QList<int> indices){ enter_draw_mode(); view->CopyFreehandLayers(indices); };
        ops.paste = [this, enter_draw_mode]{ enter_draw_mode(); return view->PasteFreehandLayers(); };
        ops.flip = [this, enter_draw_mode](QList<int> indices, bool horizontal){ enter_draw_mode(); view->FlipFreehandLayers(indices, horizontal); };
        ops.set_mask = [this, enter_draw_mode](int i, int mask, bool inverted){ enter_draw_mode(); view->SetFreehandLayerMask(i, mask, inverted); };
        ops.set_depth_enabled = [this, enter_draw_mode](bool on){ enter_draw_mode(); view->SetFreehandDepthEnabled(on); };
        ops.set_depth = [this, enter_draw_mode](QList<int> indices, double depth){ enter_draw_mode(); view->SetFreehandLayerDepth(indices, depth); };
        ops.reset_depths = [this, enter_draw_mode]{ enter_draw_mode(); view->ResetFreehandLayerDepths(); };
        refresh_freehand_panel = BuildLayerSection(advanced_draw_tab, col, ops, &freehand_panel_sync);
        // queued, like the vector panel's: an edit can announce itself from inside the list's own
        // signals (a rename, a visibility toggle), and rebuilding there would delete that item
        auto refresh_layers = [this, ops]{
            if(refresh_freehand_panel)
                refresh_freehand_panel(ops.stick());
        };
        connect(view, &MyView::FreehandLayersChanged, this, refresh_layers, Qt::QueuedConnection);
        connect(view, &MyView::DrawModeChanged, this, refresh_layers, Qt::QueuedConnection);

        // leaving draw mode, however it happens, drops the sub-tool back to the brush
        // (EnterDrawMode() starts on it anyway) and shows no tool pressed, so none stays
        // shown as active once the session is over
        connect(view, &MyView::DrawModeChanged, this, [this, sync_tool_buttons](bool active){
            if(!active)
                view->SetDrawTool(MyView::DT_BRUSH);
            sync_tool_buttons();
        });
        // no freehand selected any more (another stick, none, a deleted one, another frame): leave
        // draw mode and take the Draw Mode panel down. Hooked on the scene's selection, which
        // every one of those paths changes, instead of on each path. Queued, so it runs after the
        // edit that changed the selection has finished. Not while the Freehand tool is armed: it
        // shows the panel before its stick exists.
        connect(scene, &QGraphicsScene::selectionChanged, this, [this]{
            Animation *anim = view->my_animation;
            if(anim->TabType() != StickData::FREEHAND || view->tool == DRAWFREEHAND
                    || anim->current_frame == nullptr)
                return;
            auto current = [anim]()->StickData*{
                Frame *frame = anim->CurrentFrame();
                return frame->CurrentStickFigure() ? frame->CurrentStick() : nullptr;
            };
            StickData *cs = current();
            if(cs != nullptr && cs->stick_type == StickData::FREEHAND)
                return;
            view->ExitDrawMode(); // no-op outside draw mode; it re-selects its own stick when it ends,
            cs = current();       // so the current stick is read again
            if(cs != nullptr && cs->stick_type == StickData::FREEHAND)
                return;
            anim->UpdateTab(cs != nullptr ? cs->stick_type : -1);
        }, Qt::QueuedConnection);
        // the canvas is painted through the transform it entered with (EnterDrawMode()
        // bakes it into the pixels and resets it): changing it mid-session would shift the strokes
        connect(view, &MyView::DrawModeChanged, advanced_transform_tab, &QWidget::setDisabled);

        // the tools added later (magic wand, smudge, blur, magnet, burn, dodge, sponge), created last
        // (AddToolWithOptions()), the buttons after the first nine tools
        QList<QPair<int, QWidget*>> option_rows; // (draw tool, the row shown only while it is active)
        auto add_tool = [this, tool_group, palette, col, &option_rows](const QString &name, const char *icon,
                                                                       const QString &tip, int id){
            QWidget *row = AddToolWithOptions(advanced_draw_tab, palette, tool_group, col, name, icon, tip, id);
            option_rows << qMakePair(id, row);
            return row;
        };
        QWidget *wand_row = add_tool("drawWand", ":/resources/36_wand_00001.png",
            tr("Magic wand: click selects the connected area of similar colour ({addToSelection} adds, {removeFromSelection} subtracts)"),
            MyView::DT_WAND);
        AddOptionSpin(wand_row, "drawWandTolerance", tr("Tolerance"), 0, 255, &view->draw_wand_tolerance,
                      tr("Largest difference per colour channel from the clicked pixel (0 = that exact colour)"));
        AddOptionSpin(wand_row, "drawWandSmoothness", tr("Smoothness"), 0, 200, &view->draw_wand_smooth,
                      tr("0 = off; rounds the picked area like Selection > Smooth selection"), tr(" px"));
        QWidget *smudge_row = add_tool("drawSmudge", ":/resources/36_smudge_00001.png",
            tr("Smudge: drag painted pixels along with the brush"), MyView::DT_SMUDGE);
        AddOptionSpin(smudge_row, "drawSmudgeForce", tr("Force"), 0, 100, &view->draw_smudge_force,
                      tr("How much paint the brush drags along (100% = it carries it all the way)"), tr("%"));
        QWidget *blur_row = add_tool("drawBlur", ":/resources/36_blur_00001.png",
            tr("Blur: soften the pixels under the brush (a bigger brush blurs wider)"), MyView::DT_BLUR);
        AddOptionSpin(blur_row, "drawBlurStrength", tr("Intensity"), 0, 100, &view->draw_blur_strength,
                      tr("How much each pass of the brush blurs"), tr("%"));
        QWidget *magnet_row = add_tool("drawMagnet", ":/resources/36_magnet_00001.png",
            tr("Magnet: drag to move the painted pixels around the press, less the farther they are"),
            MyView::DT_MAGNET);
        AddOptionSpin(magnet_row, "drawMagnetStrength", tr("Intensity"), 0, 100, &view->draw_magnet_strength,
                      tr("How much of the drag the pixel under the press follows"), tr("%"));
        QWidget *burn_row = add_tool("drawBurn", ":/resources/36_burn_00001.png",
            tr("Burn: darken the pixel colour under the brush (a bigger brush burns wider)"),
            MyView::DT_BURN);
        AddOptionSpin(burn_row, "drawBurnStrength", tr("Exposure"), 0, 100, &view->draw_burn_strength,
                      tr("How strongly the burn tone curve darkens the pixels"), tr("%"));
        QWidget *dodge_row = add_tool("drawDodge", ":/resources/36_dodge_00001.png",
            tr("Dodge: lighten the pixel colour under the brush (a bigger brush dodges wider)"),
            MyView::DT_DODGE);
        AddOptionSpin(dodge_row, "drawDodgeStrength", tr("Exposure"), 0, 100, &view->draw_dodge_strength,
                      tr("How strongly the dodge tone curve lightens the pixels"), tr("%"));
        const QList<QPair<QString, int>> tone_ranges = {
            {tr("Shadows"), MyView::TONE_SHADOWS},
            {tr("Midtones"), MyView::TONE_MIDTONES},
            {tr("Highlights"), MyView::TONE_HIGHLIGHTS}
        };
        AddOptionCombo(burn_row, "drawBurnRange", tr("Range"), tone_ranges, &view->draw_burn_range,
                       tr("Which tones the burn curve affects most"));
        AddOptionCombo(dodge_row, "drawDodgeRange", tr("Range"), tone_ranges, &view->draw_dodge_range,
                       tr("Which tones the dodge curve affects most"));
        QWidget *sponge_row = add_tool("drawSponge", ":/resources/36_sponge_00001.png",
            tr("Sponge: saturate or desaturate the pixel colour under the brush (alpha unchanged)"),
            MyView::DT_SPONGE);
        AddOptionSpin(sponge_row, "drawSpongeFlow", tr("Flow"), 0, 100, &view->draw_sponge_flow,
                      tr("How much saturation each dab adds or removes"), tr("%"));
        const QList<QPair<QString, int>> sponge_modes = {
            {tr("Desaturate"), MyView::SPONGE_DESATURATE},
            {tr("Saturate"), MyView::SPONGE_SATURATE}
        };
        AddOptionCombo(sponge_row, "drawSpongeMode", tr("Mode"), sponge_modes, &view->draw_sponge_mode,
                       tr("Whether the sponge removes or boosts saturation"));
        // a row shows only while its tool is the active draw tool. Connected after the idClicked
        // handler above, so a click is read after SetDrawTool(); every draw-mode exit emits
        // DrawModeChanged(false), and an entry starts on the brush
        auto sync_option_rows = [this, option_rows]{
            for(const QPair<int, QWidget*> &row : option_rows)
                row.second->setVisible(view->draw_mode && view->draw_tool == row.first);
        };
        connect(tool_group, &QButtonGroup::idClicked, this, sync_option_rows);
        connect(view, &MyView::DrawModeChanged, this, sync_option_rows);

        // the morph rig of the selected freehand (MyView "Morph rig"): add, pose and rest-edit tools in
        // the same group, one option row for the three (the selected vertex's weight and size, which new
        // vertices take too)
        QWidget *morph_row = AddToolWithOptions(advanced_draw_tab, palette, tool_group, col, "drawMorphAdd",
            ":/resources/36_pin_add_00001.png",
            tr("Add morph vertices: click starts a new rig ({morphChain}+click continues the chain from the selected vertex); "
               "shows the drawing at rest"), MORPH_TOOL_ID + MyView::VT_MORPH_ADD);
        AddToolButton(palette, tool_group, "drawMorphMove", ":/resources/36_pin_displace_00001.png",
            tr("Move morph vertices: drag turns a vertex about its parent and its chain follows, deforming "
               "the drawing ({morphChain}+drag moves that vertex alone); {delete} removes it and its chain"),
            MORPH_TOOL_ID + MyView::VT_MORPH_MOVE);
        AddToolButton(palette, tool_group, "drawMorphEdit", ":/resources/36_pin_transform_00001.png",
            tr("Edit morph vertices: move the rig's rest position without deforming the drawing"),
            MORPH_TOOL_ID + MyView::VT_MORPH_EDIT);
        QSpinBox *morph_weight_spin = AddOptionSpin(morph_row, "drawMorphWeight", tr("Weight"), 0, 100, &view->morph_weight,
            tr("How strongly the pixels around the selected vertex follow it"), tr("%"));
        QSpinBox *morph_size_spin = AddOptionSpin(morph_row, "drawMorphSize", tr("Size"), 1, 2000, &view->morph_size,
            tr("Influence radius of the selected vertex"), tr(" px"));
        // after AddOptionSpin()'s own connection, so the view's value is already written
        auto apply_morph = [this]{ view->SetMorphVertexParams(view->morph_weight, view->morph_size); };
        connect(morph_weight_spin, QOverload<int>::of(&QSpinBox::valueChanged), this, apply_morph);
        connect(morph_size_spin, QOverload<int>::of(&QSpinBox::valueChanged), this, apply_morph);
        // a second row: the selected freehand's weighting method (StickData::morph_binding), per stick
        QWidget *binding_row = new QWidget(advanced_draw_tab);
        binding_row->setObjectName("drawMorphBindingOptions");
        QHBoxLayout *binding_layout = new QHBoxLayout(binding_row);
        binding_layout->setContentsMargins(0, 0, 0, 0);
        binding_layout->addWidget(new QLabel(tr("Weights"), binding_row));
        QRadioButton *circles_radio = new QRadioButton(tr("Circles"), binding_row);
        circles_radio->setObjectName("drawMorphCirclesRadio");
        circles_radio->setToolTip(tr("Each vertex moves only the pixels inside its circle; the rest stay put"));
        QRadioButton *bones_radio = new QRadioButton(tr("Bones"), binding_row);
        bones_radio->setObjectName("drawMorphBonesRadio");
        bones_radio->setToolTip(tr("Every pixel follows its nearest bones (no fold at the circle edge); "
                                   "a vertex left unmoved keeps the drawing around it still"));
        binding_layout->addWidget(circles_radio);
        binding_layout->addWidget(bones_radio);
        binding_layout->addStretch();
        QPushButton *apply_pose_btn = new QPushButton(tr("Apply pose"), binding_row);
        apply_pose_btn->setObjectName("drawMorphApplyBtn");
        apply_pose_btn->setToolTip(tr("Make the deformed drawing the new drawing and the current vertex "
                                      "positions the new rest pose (this frame only)"));
        binding_layout->addWidget(apply_pose_btn);
        connect(apply_pose_btn, &QPushButton::clicked, this, [this]{
            const StickData *s = view->MorphStick();
            // refused although posed: a warped layer would pass MORPH_MAX_SIDE
            if(!view->ApplyMorphPose() && s != nullptr && MorphPosed(s->morph_vertices))
                QMessageBox::warning(this, tr("Apply pose"),
                    tr("The deformed drawing would be larger than %1 pixels a side: the pose was not applied.")
                        .arg(MORPH_MAX_SIDE));
        });
        binding_row->hide();
        col->insertWidget(col->indexOf(morph_row) + 1, binding_row);
        connect(circles_radio, &QRadioButton::clicked, this, [this]{ view->SetMorphBinding(MorphBinding::Circles); });
        connect(bones_radio, &QRadioButton::clicked, this, [this]{ view->SetMorphBinding(MorphBinding::Bones); });
        auto sync_morph = [this, morph_row, morph_weight_spin, morph_size_spin, binding_row, circles_radio, bones_radio]{
            morph_row->setVisible(MyView::IsMorphTool(view->vector_tool));
            QSignalBlocker mute_weight(morph_weight_spin), mute_size(morph_size_spin);
            morph_weight_spin->setValue(view->morph_weight);
            morph_size_spin->setValue(view->morph_size);
            const StickData *s = view->MorphStick();
            binding_row->setVisible(morph_row->isVisibleTo(morph_row->parentWidget()) && s != nullptr);
            if(s != nullptr)
                (s->morph_binding == MorphBinding::Bones ? bones_radio : circles_radio)->setChecked(true);
        };
        connect(view, &MyView::VectorToolChanged, this, sync_morph);
        connect(view, &MyView::MorphVerticesChanged, this, sync_morph);
        // the radios follow the stick: a selection (UpdateSliders() calls the freehand panel's
        // refresh) and an undo (queued: after the frame is rebuilt) echo the morph stick's binding
        refresh_freehand_panel = [layers = refresh_freehand_panel, sync_morph](StickData *s){
            if(layers)
                layers(s);
            sync_morph();
        };
        connect(view, &MyView::UndoIndexChanged, this, sync_morph, Qt::QueuedConnection);
        connect(view, &MyView::VectorToolChanged, this, sync_tool_buttons);
        // no final addStretch: the splitter with the grid fills the vertical space
    }

    BuildVectorPanel(); // the VECTOR panel: after view exists, like the panels above
    BuildStyleCombos(); // dopo che view esiste: legge my_brush/my_pen per i due segnacolore
    BuildStyleTabs();   // e subito dopo: raggruppa le caselle che BuildStyleCombos() ha creato
    BuildBrushTab();    // after BuildStyleTabs(), whose tab widget it joins
    BuildResizableSidebars();

    AddFrame();
    num = scene->items();
    view->my_animation->CurrentFrame()->CurrentStickFigure() = view->my_animation->CurrentFrame()->stick_figures[0];
    // one tab per open animation, right above the canvas. Not movable: tab index == index in
    // view->documents (MyMainWindow::SyncAnimationTabs() keeps the two in step)
    animation_tabs = new QTabBar(this);
    animation_tabs->setObjectName("animationTabBar"); // samctl addresses it by name
    animation_tabs->setTabsClosable(true);
    animation_tabs->setExpanding(false);
    animation_tabs->setDocumentMode(true);
    ui->viewLayout->addWidget(animation_tabs);
    //inserisci il pannello nella finestra
    ui->viewLayout->addWidget(view);
    // multi-selezione dalla lista layer: Ctrl/Shift-click sulle righe seleziona più
    // figure insieme, esattamente come il rettangolo di selezione sulla tela
    ui->stickLayerView->setSelectionMode(QAbstractItemView::ExtendedSelection);
    connect(ui->stickLayerView, &QListWidget::itemSelectionChanged, this, [this](){
        if(view->multi_widget_sync)
            return; // eco della sincronizzazione fatta da MyView, non input dell'utente
        QList<QListWidgetItem*> rows = ui->stickLayerView->selectedItems();
        if(rows.count() > 1){
            QList<StickFigure*> figures;
            for(QListWidgetItem *item : rows)
                figures.append(qvariant_cast<StickFigure*>(item->data(Qt::UserRole)));
            view->SetMultiSelectionList(figures);
        }
        else if(view->MultiSelectionActive()){
            view->ClearMultiSelection(); // tornati a una riga sola: la multi decade
        }
    });
    // right click on a layer row: the layer options of THAT row's figure
    ui->stickLayerView->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(ui->stickLayerView, &QListWidget::customContextMenuRequested, this, [this](const QPoint &pos){
        QListWidgetItem *row = ui->stickLayerView->itemAt(pos);
        if(row == nullptr)
            return; // empty area: no layer to configure
        StickFigure *figure = qvariant_cast<StickFigure*>(row->data(Qt::UserRole));
        QMenu menu(this);
        QAction *options_action = menu.addAction(tr("Layer options..."));
        if(menu.exec(ui->stickLayerView->viewport()->mapToGlobal(pos)) == options_action)
            ShowLayerOptions(figure);
    });
    // the Variations tab follows the selection: queued, so a burst of signals from one edit (undo
    // index, restore, frame change) rebuilds the lists after the edit is complete
    connect(ui->toolsTabWidget, &QTabWidget::currentChanged, this, &Widget::RefreshVariationPanel);
    connect(view, &MyView::SelectionChanged, this, &Widget::RefreshVariationPanel, Qt::QueuedConnection);
    connect(view, &MyView::UndoIndexChanged, this, &Widget::RefreshVariationPanel, Qt::QueuedConnection);
    connect(ui->stickLayerView, &QListWidget::currentItemChanged, this, &Widget::RefreshVariationPanel, Qt::QueuedConnection);
    // each name field shows the selected row's name, ready to be edited and renamed
    connect(ui->stickVariationList, &QListWidget::currentItemChanged, this, [this](QListWidgetItem *item){
        ui->stickVariationNameEdit->setText(item ? item->text() : QString());
    });
    connect(ui->figureVariationList, &QListWidget::currentItemChanged, this, [this](QListWidgetItem *item){
        ui->figureVariationNameEdit->setText(item ? item->text() : QString());
    });
    // "Fast move": layer effects are hidden while the mouse drags and come back on release
    connect(ui->fastMoveCheckBox, &QCheckBox::toggled, this, [this](bool on){
        view->fast_move_effects = on;
    });
    // "Frozen handles": every frozen stick's view, current frame or not (visited frames keep their
    // views off-scene). Only frozen ones: the box changes nothing else, and draw mode's hidden
    // handles must stay hidden
    connect(ui->frozenHandlesCheckBox, &QCheckBox::toggled, this, [this](bool on){
        StickGraphicsItem::show_frozen_handles = on;
        for(Frame *frame : view->my_animation->frame_list)
            for(StickData *s : frame->total_sticks)
                if(s->frozen && s->view && s != view->draw_target)
                    s->view->SyncHandleVisibility();
    });
    //json read
    if(!QFile::exists(lib_folder.path()+"/defaultLib.samlib")){
        view->SaveLibrary(lib_folder.path()+"/defaultLib.samlib");
    }
    else{
        view->LoadLibrary(lib_folder.path()+"/defaultLib.samlib");
    }
    BindShortcutTexts();
    QString jsonConfigPath = program_folder.path()+"/config.json";
    const bool first_run = !QFile::exists(jsonConfigPath);
    if(first_run){
        CreateJson(jsonConfigPath);
    }
    else{
        ReadJson(jsonConfigPath);
    }
#ifndef Q_OS_WIN
    // every Linux video format goes through ffmpeg, which is not bundled (NOTICE.md): record
    // the system one, and at setup (first run) ask the user to install it if there is none.
    // Later runs stay quiet: the export dialog asks again when it is actually needed
    if(!QFile::exists(FFMPEGPath)){
        const QString found = QStandardPaths::findExecutable("ffmpeg");
        if(!found.isEmpty()){
            FFMPEGPath = found;
            WriteJson();
        }
        else if(first_run){
            // queued: the main window is not shown yet, and my_widget (LocateFfmpeg()) is set by main()
            QTimer::singleShot(0, this, [this](){ PromptForFfmpeg(this); });
        }
    }
#endif
    // la licenza si accetta nell'installer (SAM.iss, LicenseFile): niente secondo prompt qui



    //crea la cornice
    my_rect = new QGraphicsRectItem(0, 0, W, H);
    my_rect->setBrush(QBrush(QColor(Qt::white)));
    limit_rect = new QGraphicsRectItem(-my_rect->rect().width()/10, -my_rect->rect().height()/10, my_rect->rect().width()*1.1, my_rect->rect().height()*1.1);
    limit_rect->setBrush(QBrush(QColor(Qt::white)));
    my_rect->setZValue(-100);
    my_rect->setPen(Qt::NoPen);
    scene->addItem(my_rect);
    scene->setSceneRect(limit_rect->rect());
    // la finestra all'avvio può essere più piccola della tela: senza questo la view parte con
    // le barre a zero, cioè sull'angolo della scena (che sta un 10% FUORI dal foglio) invece
    // che sul foglio. centerOn() qui basta perché fissa lastCenterPoint: AnchorViewCenter lo
    // riapplica al primo show e a ogni ridimensionamento successivo, e una panoramica
    // dell'utente lo aggiorna, quindi non riporta la vista indietro
    view->setResizeAnchor(QGraphicsView::AnchorViewCenter);
    view->centerOn(my_rect->sceneBoundingRect().center());
    num = scene->items();
    // adjust image editing offset sliders according to max size of scene
    img_v_offset_slider->setRange(-my_rect->rect().height(), my_rect->rect().height());
    img_v_offset_spinbox->setRange(-my_rect->rect().height(), my_rect->rect().height());
    img_h_offset_slider->setRange(-my_rect->rect().width(), my_rect->rect().width());
    img_h_offset_spinbox->setRange(-my_rect->rect().width(), my_rect->rect().width());
    elongate_spinbox->setRange(0,W);
    //check if default library exists

    my_library_list_widget->clear();
    DetectLibraries();
    my_library_list_widget->setCurrentRow(0);
}

/**
 * @details Rebuilds `recordObject` from the file and, if it parses and every expected key
 * holds a usable value, copies each value into its matching global. Otherwise (an older,
 * corrupt or hand-edited config) it returns before touching any global, so they keep the
 * defaults they start with (its only caller is the constructor), and CreateJson()
 * overwrites the file with those defaults.
 */
void Widget::ReadJson(QString path ){

    QFile file(path);
    if(!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return;
    QJsonParseError error;
    QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &error);
    file.close();
    QJsonObject recordObject = doc.object();
    // before the checks: CreateJson() below then keeps the user's keys
    ShortcutsFromJson(recordObject.value("Shortcuts").toObject());
    // toInt() turns a non-number into 0, so a number is checked for type and range
    auto number_in = [&recordObject](const char *key, int min, int max){
        const int value = recordObject.value(QString(key)).toInt(min - 1);
        return value >= min && value <= max;
    };
    if( error.error != QJsonParseError::NoError ||
        !number_in("Width", 1, INT_MAX) ||
        !number_in("Height", 1, INT_MAX) ||
        !number_in("Fps", 1, INT_MAX) ||
        !recordObject.contains(QString("First time opened")) ||
        !recordObject.value(QString("FFMPEG path")).isString() ||
        !number_in("Autosave operation interval", 0, INT_MAX) ||
        !number_in("Handles size", MIN_HANDLE_SIZE, MAX_HANDLE_SIZE)
       )
    {
        CreateJson(path);
        return;
    }

    W           = recordObject.value(QString("Width")).toInt();
    H           = recordObject.value(QString("Height")).toInt();
    FPS         = recordObject.value(QString("Fps")).toInt();
    first_time_opened     = recordObject.value(QString("First time opened")).toInt();
    FFMPEGPath          = recordObject.value("FFMPEG path").toString();
    auto_save_interval    = recordObject.value(QString("Autosave operation interval")).toInt();
    handle_size          = recordObject.value(QString("Handles size")).toInt();
    // not among the keys checked above: a file from before the colour schemes must not be reset
    if(number_in("Color scheme", 0, SCHEME_COUNT - 1))
        color_scheme = recordObject.value(QString("Color scheme")).toInt();
    if(color_scheme != SCHEME_DARK) // main() applied the dark one
        ApplyColorScheme(color_scheme);
}
/**
 * @details Always targets the standard config.json path under `program_folder` — unlike
 * CreateJson(), which takes an explicit path so ReadJson() can also use it to replace a
 * malformed config found elsewhere-named during a read.
 */
void Widget::WriteJson( ){
    QString path = program_folder.path()+"/config.json";
    CreateJson(path);
}
/**
 * @details Snapshots every persisted setting (canvas size, fps, FFmpeg path, autosave
 * interval, handle size, colour scheme, changed shortcuts) into a fresh QJsonObject and overwrites the file at `path`. The
 * sole writer of config.json; ReadJson() and WriteJson() both funnel through here rather
 * than building JSON themselves.
 */
void Widget::CreateJson(QString path ){
    QJsonObject recordObject;
    recordObject.insert("First time opened", QJsonValue::fromVariant(true));
    recordObject.insert("Width", QJsonValue::fromVariant(W));
    recordObject.insert("Height", QJsonValue::fromVariant(H));
    recordObject.insert("Fps", QJsonValue::fromVariant(FPS));
    recordObject.insert("FFMPEG Located", QJsonValue::fromVariant(false));
    recordObject.insert("FFMPEG path", QJsonValue::fromVariant(FFMPEGPath));
    recordObject.insert("Autosave operation interval", QJsonValue::fromVariant(auto_save_interval));
    recordObject.insert("Handles size", QJsonValue::fromVariant(handle_size));
    recordObject.insert("Color scheme", QJsonValue::fromVariant(color_scheme));
    recordObject.insert("Shortcuts", ShortcutsToJson());
    QJsonDocument doc(recordObject);
    QFile file(path);
    if(!file.open(QIODevice::WriteOnly))
        return;
    file.write(doc.toJson());
    file.close();
}
/**
 * @details Each per-user folder (program root, libraries, brushes, patterns, temp render,
 * animations, stick figures, video export) is created independently if missing — a
 * fresh install has none of them yet, but a folder deleted by hand later should also be
 * silently recreated rather than causing every subsequent file operation to fail.
 * Outside Windows it then seeds the content bundled with the package (SeedBundledContent()),
 * which the Windows installer copies itself.
 */
void Widget::CreatePaths(){
    QString  path = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    program_folder = QDir(path+"/SAM");
    if(program_folder.exists()){
        qDebug("folder located");
    }
    else{
        qDebug("folder created");
        program_folder.mkpath(path+"/SAM");
    }
    lib_folder = QDir(path+"/SAM/Libraries");
    if(!lib_folder.exists()){
        qDebug("library folder created");
        lib_folder.mkpath(path+"/SAM/Libraries");
    }
    brush_folder = QDir(path+"/SAM/Brushes");
    if(!brush_folder.exists()){
        qDebug("brush folder created");
        brush_folder.mkpath(path+"/SAM/Brushes");
    }
    pattern_folder = QDir(path+"/SAM/myPatterns");
    if(!pattern_folder.exists()){
        qDebug("pattern folder created");
        pattern_folder.mkpath(path+"/SAM/myPatterns");
    }
    temp_render_folder = QDir(path+"/SAM/temporaryRender");
    if(!temp_render_folder.exists()){
        qDebug("temporary render folder created");
        temp_render_folder.mkpath(path+"/SAM/temporaryRender");
    }
    my_animations_folder = QDir(path+"/SAM/myAnimations");
    if(!my_animations_folder.exists()){
        qDebug("my_animation folder created");
        my_animations_folder.mkpath(path+"/SAM/myAnimations");
    }
    my_stick_figures_folder = QDir(path+"/SAM/myStickFigures");
    if(!my_stick_figures_folder.exists()){
        qDebug("Stickfigure folder created");
        my_stick_figures_folder.mkpath(path+"/SAM/myStickFigures");
    }

    my_video_export_folder = QDir(path+"/SAM/myExportedVideos");
    if(!my_video_export_folder.exists()){
        qDebug("Stickfigure folder created");
        my_video_export_folder.mkpath(path+"/SAM/myExportedVideos");
    }
#ifndef Q_OS_WIN
    // <prefix>/bin/SAM -> <prefix>/share/sam/content (SAM.pro's install layout, AppImage too)
    SeedBundledContent(QCoreApplication::applicationDirPath() + "/../share/sam/content",
                       program_folder.path(), APP_VERSION);
#endif
}
/**
 * @details Iterates every entry in the libraries folder and adds one list item per
 * *.samlib file found, storing its full path as the item's user-role data (read back by
 * on_libraryList_currentRowChanged() and friends). Called at startup and after any
 * operation that adds/removes/renames a library file, since the list widget has no
 * other way to notice filesystem changes made outside the app.
 */
void Widget::DetectLibraries(){
    QDirIterator dirIt(lib_folder.path(),QDir::AllEntries);
    while (dirIt.hasNext()) {
        dirIt.next();
        if (QFileInfo(dirIt.filePath()).isFile()){
            QString suffix = QFileInfo(dirIt.filePath()).suffix();
            if (suffix == "samlib" || suffix == "marlib"){ // .marlib: estensione pre-rebrand, stesso formato
                QListWidgetItem * item = new QListWidgetItem(my_library_list_widget);
                QVariant newData(QVariant::fromValue(dirIt.filePath()));
                item->setData(Qt::UserRole,newData);
                item->setData(Qt::DisplayRole,dirIt.fileName());
                my_library_list_widget->addItem(item);
            }
        }
    }
}
/**
 * @details undoFlag (removed in Phase 4) used to be raised here before `delete view`.
 * It's no longer needed: `~StickFigure()`'s cleanup (scene removal, the sticks
 * themselves) is safe to run unconditionally now, and the `scene` it touches is still
 * alive at this point, since `delete ui` runs after `delete view` below.
 */
Widget::~Widget()
{
    // the tab teardown below can switch toolsTabWidget's current tab (removing the open IK
    // or advanced tab lands on Variations), and RefreshVariationPanel() would then read the
    // deleted view: stop the tab widget from calling back into this half-destroyed Widget
    disconnect(ui->toolsTabWidget, nullptr, this, nullptr);
    delete view;
    // setParent(nullptr) prima della delete: se il tab è attualmente inserito in my_tab_widget,
    // lo scollega evitando che venga cancellato due volte (una qui, una dalla cascata di Qt);
    // se non è mai stato selezionato in questa sessione non ha comunque un parent, quindi è un no-op sicuro
    advanced_line_tab->setParent(nullptr);
    delete advanced_line_tab;
    advanced_circle_tab->setParent(nullptr);
    delete advanced_circle_tab;
    advanced_taper_tab->setParent(nullptr);
    delete advanced_taper_tab;
    advanced_rect_tab->setParent(nullptr);
    delete advanced_rect_tab;
    advanced_ik_tab->setParent(nullptr);
    delete advanced_ik_tab;
    advanced_draw_tab->setParent(nullptr);
    delete advanced_draw_tab;
    advanced_transform_tab->setParent(nullptr);
    delete advanced_transform_tab;
    advanced_vector_tab->setParent(nullptr);
    delete advanced_vector_tab;
    qDeleteAll(frame_copy_buffer); // il buffer copia-frame è nostro (era un globale mai liberato)
    delete ui;
}


/// @details Switches to the freehand line tool (MyView::mousePressEvent() dispatches on it).
void Widget::on_drawBtn_clicked()
{
    view->SetTool(DRAW);
}

/// @details Switches back to plain selection/arrow mode (no active drawing/edit tool).
void Widget::on_cursor_clicked()
{
    view->SetTool(NOTOOL);
}

/// @details Snapshots undo, then delegates to AddStick() for the actual layer creation.
void Widget::on_addStickBtn_clicked()
{
    view->ExitDrawMode(); // aggiungere un layer chiude la sessione di disegno (nuovo layer diventa corrente)
    view->StoreUndo();
    AddStick();
}

StickFigure* Widget::AddStick(){
    StickFigure * added = view->my_animation->CurrentFrame()->AddStickFigure(ui->stickLayerView, stick_figure_name_text->toPlainText());
    stick_figure_name_text->clear();
    return added;
}
/// @details Mirrors the new pen width onto the (read-only display) thickness slider.
void Widget::on_thicknessSpinBox_valueChanged(int arg1)
{
    view->my_pen.setWidth(arg1);
    ui->lineThicknessSlider->setValue(arg1);
}

/**
 * @details Designer fires this both when the user clicks a different layer row and when
 * a row is removed out from under the current selection (current == nullptr in that
 * case, correctly ignored here since there is nothing to select).
 */
void Widget::on_stickLayerView_currentItemChanged(QListWidgetItem *current, QListWidgetItem *previous)
{
    // cambiare layer selezionato chiude la sessione di disegno (finalizza il freehand del
    // layer corrente prima di spostarsi). Guardato su draw_mode così i cambi di selezione
    // PROGRAMMATICI (ripopolamento lista) non paghino nulla fuori da draw mode
    if(view->draw_mode)
        view->ExitDrawMode();
    if(current != nullptr)
    {
        qDebug("layer clicked");
        QVariant  retrievedData = (current->data(Qt::UserRole));
        StickFigure* cs = qvariant_cast<StickFigure*>(retrievedData);
        view->my_animation->UpdateSelection(cs);
        // sposta box/perno/maniglie sulla nuova figura: UpdateSelection cambia solo il modello,
        // le decorazioni di selezione resterebbero sulla figura precedente (spec)
        view->RefreshSelectionForCurrentLayer();
    }

}

/// @details Deletes the stickfigure layer currently selected in the layer list widget
/// (or the whole multi-selection when one is active).
void Widget::on_deleteStickFigureBtn_clicked()
{
    // finalizza la sessione di disegno prima di rimuovere il layer (che libererebbe lo
    // stick del freehand → dangling / use-after-free)
    view->ExitDrawMode();
    if(view->MultiSelectionActive()){
        view->DeleteMultiSelection();
        return;
    }
    view->DeleteStickFigure();
}

void Widget::on_moveLayerUpBtn_clicked()
{
    // increment negativo = verso la riga 0 = verso l'alto nella lista: prima era invertito
    // rispetto alla freccia dell'icona (spostava il layer verso il basso)
    view->MoveStickFigureZ(-1, MODE_UP);
}

void Widget::on_moveLayerDownBtn_clicked()
{
    // increment positivo = verso l'ultima riga = verso il basso nella lista: prima era invertito
    // rispetto alla freccia dell'icona (spostava il layer verso l'alto)
    view->MoveStickFigureZ(1, MODE_DOWN);
}

/// @details Switches to the circle-drawing tool.
void Widget::on_drawCircleBtn_clicked()
{
    view->SetTool(DRAWCIRCLE);
}

/// @details Switches to the elongate tool (drag a stick's free end to lengthen/shorten it).
void Widget::on_elongateBtn_clicked()
{
    view->SetTool(ELONGATE);
}

/// @details In draw mode steps the draw-session stroke chain, otherwise the frame undo
/// stack — MyView::Undo() routes it (same as the Ctrl+Z shortcut).
void Widget::on_undoBtn_clicked()
{
    view->Undo();
}

/// @details Draw-mode-aware redo, mirror of on_undoBtn_clicked(); MyView::Redo() routes it.
void Widget::on_redoBtn_clicked()
{
    view->Redo();
}
/// @details Delegates to AddFrame(); the undo snapshot is taken there, not here.
void Widget::on_addFrameBtn_clicked()
{
    AddFrame();
}
/**
 * @details Inserts the new frame right after whichever frame is current (or at position
 * 0 for the very first frame), moves to it, and gives it one empty stickfigure layer so
 * the user always has something to draw into immediately.
 */
void Widget::AddFrame(void)
{
    view->StoreUndo(CMD_ADDFRAME);
    int pos = 0;
    if(view->my_animation->frame_list.count()>=1)
    {
        pos = view->my_animation->CurrentFrame()->frame_number+1;
    }
    Frame* addedFrame = SetUpFrame(pos);
    view->MoveToFrame(addedFrame);

    auto num = scene->items();
    AddStick();
    num = scene->items();
    //view->my_animation->StoreUndo();
}

/// @details Thin forwarder — see the header doc for MyView::SetUpFrame()'s actual work.
Frame* Widget::SetUpFrame(int pos){
    return view->SetUpFrame(pos);

}
/**
 * @details Extracts the current frame into a fresh FrameData snapshot, creates a new
 * frame right after it, and repopulates that new frame from the snapshot
 * (PopulateLiveFrame()) — i.e. a duplicate, not a reference: editing the copy never
 * touches the original.
 */
void Widget::on_copyFrame_clicked()
{
    view->ExitDrawMode(); // finalizza il disegno prima di duplicare il frame (snapshot pulito)
    view->StoreUndo(CMD_ADDFRAME);
    // snapshot dati del frame corrente (Phase 2b): niente stream né switchFrameFlag
    FrameData *snapshot = ExtractFrameData(*view->my_animation->CurrentFrame());
    // prepare new frame
    int pos = 0;
    if(view->my_animation->frame_list.count()>=1)
    {
        pos = view->my_animation->CurrentFrame()->frame_number+1;
    }
    Frame* addedFrame = SetUpFrame(pos);
    PopulateLiveFrame(addedFrame,*snapshot,true,true);
    delete snapshot;
    // update frame name
    addedFrame->frame_number++;
    // move to new frame
    view->MoveToFrame(addedFrame);
    // update list icons
    view->UpdateFrameOrder(view->my_animation->CurrentFrame());

}

/// @details Re-renders the onion-skin overlay for the new skin count. Takes the int overload:
/// Qt 6 dropped QSpinBox::valueChanged(QString), so a QString slot never auto-connected and the
/// count only showed at the next frame change.
void Widget::on_onionSkinSpinBox_valueChanged(int)
{
    view->UpdateOnionSkins();
}

/**
 * @details Refuses to delete the last remaining frame — an animation always has at least
 * one. With several rows selected in the frame list the whole block goes in ONE undo step
 * (MyView::DeleteFrames()); the single-frame path is the historical one, which needs no
 * snapshot of its own beyond StoreUndo()'s.
 */
void Widget::on_deleteFrameBtn_clicked()
{
    // finalizza un'eventuale sessione di disegno PRIMA di cancellare il frame (che
    // libererebbe lo stick del freehand → dangling); così lo snapshot cattura il disegno
    // già ritagliato e non c'è use-after-free
    view->ExitDrawMode();
    QList<Frame *> selected = SelectedFrames();
    if(selected.count() > 1){
        // il blocco è contiguo per costruzione (ContiguousSelection), quindi primo
        // frame_number + quanti sono lo descrivono per intero
        view->DeleteFrames(selected.first()->frame_number, selected.count());
        return;
    }
    if(view->my_animation->frame_list.count()>1){
        view->StoreUndo(CMD_DELETEFRAME);
        view->DeleteFrame(view->my_animation->CurrentFrame());
        view->MoveToFrame(view->my_animation->CurrentFrame());
    }
}

/**
 * @details Switches the displayed frame to whichever row was clicked in the frame list —
 * unless the click is extending the selection (shift), in which case the frame shown must
 * stay the one the selection started from: Qt has already extended the block by the time
 * this fires, and MoveToFrame() would both switch frame and collapse the selection back to
 * a single row through its setCurrentItem() call.
 */
void Widget::on_frameListWidget_itemClicked(QListWidgetItem *item)
{
    if(QApplication::keyboardModifiers() & Qt::ShiftModifier)
        return;
    view->ExitDrawMode(); // il cambio frame chiude la sessione di disegno (finalizza sul frame corrente)
    view->StoreUndo(CMD_MOVETOFRAME);
    QVariant  retrievedData = (item->data(Qt::UserRole));
    Frame* cs = qvariant_cast<Frame*>(retrievedData);

    view->MoveToFrame(cs);
}

/// @details See the header for why the rows are walked in order instead of via selectedItems().
QList<Frame *> Widget::SelectedFrames() const
{
    QList<Frame *> frames;
    for(int row = 0; row < my_frame_widget_list->count(); row++){
        QListWidgetItem *item = my_frame_widget_list->item(row);
        if(!item->isSelected())
            continue;
        Frame *frame = qvariant_cast<Frame*>(item->data(Qt::UserRole));
        if(frame != nullptr)
            frames.append(frame);
    }
    if(frames.isEmpty() && view->my_animation->CurrentFrame() != nullptr)
        frames.append(view->my_animation->CurrentFrame()); // nessuna riga selezionata: il frame mostrato
    return frames;
}

/**
 * @details Frame names are optional labels shown next to the frame number in the
 * thumbnail (Frame::UpdateLabel() bakes both into the icon, since the list's native item
 * label is not used). itemClicked fires first on a double click, so the frame being
 * renamed is already the current one. Not undoable, exactly like the layer rename in
 * on_stickLayerView_itemDoubleClicked() — but Cancel keeps the previous name instead of
 * clearing it.
 */
void Widget::on_frameListWidget_itemDoubleClicked(QListWidgetItem *item)
{
    Frame *frame = qvariant_cast<Frame*>(item->data(Qt::UserRole));
    if(frame == nullptr)
        return;
    bool confirmed = false;
    QString text = QInputDialog::getText(this, tr("Rename frame"), tr("Frame name"),
                                         QLineEdit::Normal, frame->name, &confirmed);
    if(!confirmed)
        return;
    frame->name = text;
    frame->UpdateLabel();
}

/**
 * @details Builds the prompt in code (a spinbox for N and the two direction radios are
 * smaller here than a dedicated .ui, same reasoning as the vertex panel in the
 * constructor). Each direction is offered only if the neighbour frame exists — previous
 * needs a frame before the current one, next a frame after it — and the pair is always
 * passed to MyView::GenerateInbetweens() as (first frame index, N), the first of the two
 * being the start of the interpolation. Every structural check lives there, so a refusal
 * comes back as text and is shown as-is.
 */
void Widget::on_generateInbetweenBtn_clicked()
{
    view->ExitDrawMode();
    if(view->my_animation->CurrentFrame() == nullptr)
        return;
    int current_index = view->my_animation->CurrentFrame()->frame_number;
    bool has_previous = current_index >= 1;
    bool has_next = current_index + 1 < view->my_animation->frame_list.count();
    if(!has_previous && !has_next){
        QMessageBox::warning(this, tr("Generate inbetweens"),
                             tr("Interpolation needs a second frame: add a frame before or after this one."));
        return;
    }

    QDialog prompt(this);
    prompt.setWindowTitle(tr("Generate inbetweens"));
    QVBoxLayout *rows = new QVBoxLayout(&prompt);
    QHBoxLayout *count_row = new QHBoxLayout();
    count_row->addWidget(new QLabel(tr("Frames to generate"), &prompt));
    QSpinBox *count_spinbox = new QSpinBox(&prompt);
    count_spinbox->setRange(1, 100);
    count_spinbox->setValue(1);
    count_row->addWidget(count_spinbox);
    rows->addLayout(count_row);
    QRadioButton *previous_radio = new QRadioButton(tr("Between the previous frame and this one"), &prompt);
    QRadioButton *next_radio = new QRadioButton(tr("Between this frame and the next one"), &prompt);
    count_spinbox->setObjectName("inbetweenCountSpin");
    previous_radio->setObjectName("inbetweenPreviousRadio");
    next_radio->setObjectName("inbetweenNextRadio");
    previous_radio->setEnabled(has_previous);
    next_radio->setEnabled(has_next);
    previous_radio->setChecked(has_previous); // default da spec, se il frame precedente esiste
    next_radio->setChecked(!has_previous);
    rows->addWidget(previous_radio);
    rows->addWidget(next_radio);
    QDialogButtonBox *buttons = new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel, &prompt);
    connect(buttons, &QDialogButtonBox::accepted, &prompt, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &prompt, &QDialog::reject);
    rows->addWidget(buttons);
    if(prompt.exec() != QDialog::Accepted)
        return;

    // l'ordine dei due frame determina inizio e fine: col precedente si parte da lui,
    // col successivo si parte dal frame corrente
    int start_index = previous_radio->isChecked() ? current_index - 1 : current_index;
    QString refusal = view->GenerateInbetweens(start_index, count_spinbox->value());
    if(!refusal.isEmpty())
        QMessageBox::warning(this, tr("Generate inbetweens"), refusal);
}

/// @details Prompts for a new name and renames the double-clicked layer row.
void Widget::on_stickLayerView_itemDoubleClicked(QListWidgetItem *item)
{
    QString text = QInputDialog::getText(this,"rename layer","text");
    QListWidgetItem *myItem = my_stick_figure_widget_list->item((my_stick_figure_widget_list->currentRow()));
    myItem->setData(Qt::DisplayRole, text);
    QVariant  retrievedData = (item->data(Qt::UserRole));
    StickFigure* S = qvariant_cast<StickFigure*>(retrievedData);
    S->name = text;
}
MySleeper *play = nullptr;
/**
 * @details First click: jumps to frame 0, hides onion skins for the duration of
 * playback, computes a per-frame delay from the fps spinbox, and starts a MySleeper
 * (kept in the global `play`) which renders every frame once and then flips through
 * them on its own timer. Second click (while `play` is non-null, i.e. playback is
 * running — this replaces the old separate `busy_play` flag, which always mirrored
 * exactly that condition): stops that MySleeper instead of starting a new one — this
 * button is a toggle, not a one-shot action.
 */
void Widget::on_PlayButton_clicked()
{
    if(play == nullptr){
        //parti dal frame 0, scegli il framerate
        view->MoveToFrame(view->my_animation->frame_list[0]);
        int fps = fps_spin_box->value();
        int onions = onion_skin_sb->value();
        // non voglio onionskins in questa modalità
        onion_skin_sb->setValue(0);
        view->MoveToFrame(view->my_animation->frame_list[0]);

        // calcola il delay da usare nel timer di passaggio da un frame al segunte
        int delay = 1000/fps;
        if(delay>5)
            delay = delay/2;
        play = new MySleeper(view,delay);
        onion_skin_sb->setValue(onions);
    }else{
        play->Stop();
    }
    //view->MoveToFrame(view->my_animation->frame_list[0]);

}

/// @details Switches to the view-zoom tool: drag right/up to zoom in, left/down to zoom out,
/// Shift for 10% steps. Was a one-shot "zoom x2" button, with a twin for zoom out.
void Widget::on_zoomInBtn_clicked()
{
    view->SetTool(ZOOMVIEW);
}

/// @details Returns the view to 1:1 zoom with no rotation and no pan (MyView::ResetView()).
void Widget::on_resetZoomBtn_clicked()
{
    view->ResetView();
    view->MoveToFrame(view->my_animation->CurrentFrame());
}

/// @details Switches to the view-rotation tool: drag to turn the viewport, Shift for 15° steps.
void Widget::on_rotateViewBtn_clicked()
{
    view->SetTool(ROTATEVIEW);
}

/// @details Switches to the view-pan tool: drag to move the viewport over the canvas.
void Widget::on_panViewBtn_clicked()
{
    view->SetTool(PANVIEW);
}

/**
 * @details Loads the chosen file into `image_draw_buffer` and switches to the
 * image-drawing tool; MyView::DrawCmd() reads this buffer when the user actually places
 * the image stick, so nothing is added to the scene until then.
 */
void Widget::on_drawImageBtn_clicked()
{
    QString file_name = QFileDialog::getOpenFileName(this,tr("Load Image"),
                       QString(), tr("Images (*.png *.bmp *.jpg)"));
    if(QFile::exists(file_name)){
        // SetTool PRIMA di riempire il buffer: se il tool attivo è già DRAWIMG (l'utente
        // sceglie una seconda immagine), ChangeTool() libera il buffer precedente — con
        // l'ordine invertito liberava quello appena creato (leak del vecchio + crash al
        // primo click di disegno su un puntatore nullo)
        view->SetTool(DRAWIMG);
        image_draw_buffer = new QImage(file_name );
        image_name_buffer = QFileInfo(QFile(file_name)).fileName();
    }

}
/**
 * @details A copy of the shown variation becomes the shown one. An IMAGE stick asks for the new
 * variation's picture first (what "add image" did before variations); Cancel keeps a plain copy.
 */
void Widget::on_addStickVariationBtn_clicked()
{
    StickData *stick = view->SingleSelectedStick();
    if(stick == nullptr)
        return;
    QImage image;
    QString image_name;
    if(stick->stick_type == StickData::IMAGE){
        const QString file_name = QFileDialog::getOpenFileName(this, tr("Load Image"), QString(),
                                                               tr("Images (*.png *.bmp *.jpg)"));
        if(!file_name.isEmpty() && image.load(file_name))
            image_name = QFileInfo(file_name).fileName();
    }
    view->EditStickVariations([&](StickData &data){
        AddVariation(data, image_name);
        if(!image.isNull())
            data.SetSingleImage(image, image_name);
    });
}

/// @details Applying the shown variation would be an empty undo step: skipped.
void Widget::on_applyStickVariationBtn_clicked()
{
    StickData *stick = view->SingleSelectedStick();
    const int row = ui->stickVariationList->currentRow();
    if(stick == nullptr || row < 0 || row == stick->variations.Active())
        return;
    view->EditStickVariations([row](StickData &data){ ApplyVariation(data, row); });
}

/// @details The last variation takes the stick along (MyView::DeleteStickVariation()).
void Widget::on_deleteStickVariationBtn_clicked()
{
    const int row = ui->stickVariationList->currentRow();
    if(row >= 0)
        view->DeleteStickVariation(row);
}

/// @details Same as the stick's Add, for the current layer's whole stick tree.
void Widget::on_addFigureVariationBtn_clicked()
{
    StickFigure *figure = view->my_animation->CurrentFrame()->CurrentStickFigure();
    if(figure != nullptr && !figure->stick_list.isEmpty())
        view->EditVariations(figure, [](StickFigureData &data){ AddVariation(data); });
}

void Widget::on_applyFigureVariationBtn_clicked()
{
    StickFigure *figure = view->my_animation->CurrentFrame()->CurrentStickFigure();
    const int row = ui->figureVariationList->currentRow();
    if(figure == nullptr || row < 0 || row == figure->variations.Active())
        return;
    view->EditVariations(figure, [row](StickFigureData &data){ ApplyVariation(data, row); });
}

/// @details The last variation takes the layer along (MyView::DeleteFigureVariation()).
void Widget::on_deleteFigureVariationBtn_clicked()
{
    const int row = ui->figureVariationList->currentRow();
    if(row >= 0)
        view->DeleteFigureVariation(row);
}

/// @details Duplicating the selected row inserts its copy right after it and shows the copy.
void Widget::on_duplicateStickVariationBtn_clicked()
{
    const int row = ui->stickVariationList->currentRow();
    if(row >= 0)
        view->EditStickVariations([row](StickData &data){ DuplicateVariation(data, row); });
}

/// @details Renames the selected row with the name field's text; an empty name is refused.
void Widget::on_renameStickVariationBtn_clicked()
{
    const int row = ui->stickVariationList->currentRow();
    const QString name = ui->stickVariationNameEdit->text().trimmed();
    if(row < 0 || name.isEmpty())
        return;
    view->EditStickVariations([row, name](StickData &data){ RenameVariation(data, row, name); });
}

void Widget::on_duplicateFigureVariationBtn_clicked()
{
    StickFigure *figure = view->my_animation->CurrentFrame()->CurrentStickFigure();
    const int row = ui->figureVariationList->currentRow();
    if(figure != nullptr && row >= 0)
        view->EditVariations(figure, [row](StickFigureData &data){ DuplicateVariation(data, row); });
}

void Widget::on_renameFigureVariationBtn_clicked()
{
    StickFigure *figure = view->my_animation->CurrentFrame()->CurrentStickFigure();
    const int row = ui->figureVariationList->currentRow();
    const QString name = ui->figureVariationNameEdit->text().trimmed();
    if(figure == nullptr || row < 0 || name.isEmpty())
        return;
    view->EditVariations(figure, [row, name](StickFigureData &data){ RenameVariation(data, row, name); });
}

/// @details A double click applies the row, like the Apply button.
void Widget::on_stickVariationList_itemDoubleClicked(QListWidgetItem *item)
{
    ui->stickVariationList->setCurrentItem(item);
    on_applyStickVariationBtn_clicked();
}

void Widget::on_figureVariationList_itemDoubleClicked(QListWidgetItem *item)
{
    ui->figureVariationList->setCurrentItem(item);
    on_applyFigureVariationBtn_clicked();
}

void Widget::on_stickVariationList_customContextMenuRequested(const QPoint &pos)
{
    ShowVariationMenu(ui->stickVariationList, pos);
}

void Widget::on_figureVariationList_customContextMenuRequested(const QPoint &pos)
{
    ShowVariationMenu(ui->figureVariationList, pos);
}

/// @details Every action selects the clicked row and runs the matching button's slot; Rename asks
/// for the name first and puts it in the section's name field.
void Widget::ShowVariationMenu(QListWidget *list, const QPoint &pos)
{
    QListWidgetItem *row = list->itemAt(pos);
    if(row == nullptr)
        return;
    const int index = list->row(row);
    const bool figure_list = list == ui->figureVariationList;
    QMenu menu(this);
    QAction *apply_action = menu.addAction(tr("Apply"));
    QAction *duplicate_action = menu.addAction(tr("Duplicate"));
    QAction *rename_action = menu.addAction(tr("Rename..."));
    QAction *delete_action = menu.addAction(tr("Delete"));
    QAction *chosen = menu.exec(list->viewport()->mapToGlobal(pos));
    if(chosen == nullptr)
        return;
    list->setCurrentRow(index);
    if(chosen == rename_action){
        bool confirmed = false;
        const QString name = QInputDialog::getText(this, tr("Rename variation"), tr("Variation name"),
                                                   QLineEdit::Normal, row->text(), &confirmed);
        if(!confirmed)
            return;
        (figure_list ? ui->figureVariationNameEdit : ui->stickVariationNameEdit)->setText(name);
    }
    if(figure_list){
        if(chosen == apply_action) on_applyFigureVariationBtn_clicked();
        else if(chosen == duplicate_action) on_duplicateFigureVariationBtn_clicked();
        else if(chosen == rename_action) on_renameFigureVariationBtn_clicked();
        else if(chosen == delete_action) on_deleteFigureVariationBtn_clicked();
    }
    else{
        if(chosen == apply_action) on_applyStickVariationBtn_clicked();
        else if(chosen == duplicate_action) on_duplicateStickVariationBtn_clicked();
        else if(chosen == rename_action) on_renameStickVariationBtn_clicked();
        else if(chosen == delete_action) on_deleteStickVariationBtn_clicked();
    }
}

/**
 * @details Each preview is a throwaway copy of the figure showing that variation, rendered by
 * RenderSticksIcon(): the figure at the canvas framing (like its layer icon), the stick fitted to
 * its own bounds. ponytail: one figure copy per row per refresh; cache by content_version if long
 * variation lists ever make the tab slow.
 */
void Widget::RefreshVariationPanel()
{
    if(ui->toolsTabWidget->currentWidget() != ui->variationsTab)
        return;
    ui->stickVariationList->clear();
    ui->figureVariationList->clear();
    Frame *frame = view->my_animation->current_frame;
    StickFigure *figure = frame ? frame->CurrentStickFigure() : nullptr;
    if(view->MultiSelectionActive() || figure == nullptr || figure->stick_list.isEmpty())
        figure = nullptr;
    StickData *stick = figure ? view->SingleSelectedStick() : nullptr;
    ui->figureVariationsBox->setEnabled(figure != nullptr);
    ui->stickVariationsBox->setEnabled(stick != nullptr);
    if(figure == nullptr)
        return;
    StickFigureData *data = ExtractStickFigureData(*figure);
    const int stick_index = figure->stick_list.indexOf(stick);
    auto add_row = [](QListWidget *list, const QIcon &icon, const QString &name, bool shown){
        QListWidgetItem *item = new QListWidgetItem(icon, name);
        QFont font = item->font();
        font.setBold(shown);
        item->setFont(font);
        list->addItem(item);
        if(shown)
            list->setCurrentItem(item);
    };
    for(int i = 0; i < data->variations.Count(); i++){
        StickFigureData *shown = data->Clone();
        ApplyVariation(*shown, i);
        add_row(ui->figureVariationList, RenderSticksIcon(shown->stick_list, view->scene()->sceneRect()),
                data->variations.Name(i), i == data->variations.Active());
        delete shown;
    }
    if(stick_index >= 0){
        const VariationList<StickData> &list = data->stick_list[stick_index]->variations;
        for(int i = 0; i < list.Count(); i++){
            StickFigureData *shown = data->Clone();
            StickData *shown_stick = shown->stick_list[stick_index];
            ApplyVariation(*shown_stick, i);
            add_row(ui->stickVariationList, RenderSticksIcon({shown_stick}), list.Name(i), i == list.Active());
            delete shown;
        }
    }
    delete data;
}

/**
 * @details Clears the "drag in progress" flag for this slider (see `sliderFlags`) so
 * the next drag on it takes a fresh undo snapshot instead of continuing to coalesce
 * into the one already on the stack.
 */
void Widget::on_imgHOffsetSlider_sliderReleased()
{
    sliderFlags.sliderHOffset = false;
}

/// @details See on_imgHOffsetSlider_sliderReleased() — same coalescing-flag pattern, for the vertical offset slider.
void Widget::on_imgVOfsetSlider_sliderReleased()
{
    sliderFlags.sliderVOffset = false;
}

/// @details See on_imgHOffsetSlider_sliderReleased() — same coalescing-flag pattern, for the width-scale slider.
void Widget::on_imgWSlider_sliderReleased()
{
    sliderFlags.sliderWScale = false;
}

/// @details See on_imgHOffsetSlider_sliderReleased() — same coalescing-flag pattern, for the height-scale slider.
void Widget::on_imgHSlider_sliderReleased()
{
    sliderFlags.sliderHScale = false;
}

/// @details See on_imgHOffsetSlider_sliderReleased() — same coalescing-flag pattern, for the rotation slider.
void Widget::on_imgRotationSlider_sliderReleased()
{
    sliderFlags.sliderRot = false;
}



/// @details Saves the current (in-memory, not yet on disk) library buffer as a new *.samlib file, then refreshes the library file list to include it.
void Widget::on_saveLibraryBtn_clicked()
{
    QString file_name = QFileDialog::getSaveFileName(this,tr("save SAM library"),
                       lib_folder.path(),"SAM Library(*.samlib)");
    if(file_name.length()>0){
        view->SaveLibrary(file_name);
        my_library_list_widget->clear();
        DetectLibraries();
    }
}



/// @details Adds the current stickfigure (or, with a multi-selection, every selected figure)
/// to the currently-open library buffer as a reusable item. For a single figure, prompts for
/// a name first (defaulting to the figure's current name) and stores that as the library
/// entry's name; a multi-selection is added unprompted, each figure keeping its own name
/// (naming several figures at once via one shared prompt would just collide their names).
void Widget::on_addItemToLibBtn_clicked()
{
    if(view->MultiSelectionActive()){
        view->AddStickFigureToLibrary();
        return;
    }
    StickFigure *current = view->my_animation->CurrentFrame()->CurrentStickFigure();
    if(!current)
        return;
    bool ok = false;
    QString name = QInputDialog::getText(this, tr("Add to library"), tr("Stickfigure name:"),
                                          QLineEdit::Normal, current->name, &ok);
    if(!ok)
        return;
    view->AddStickFigureToLibrary(name);
}

/// @details Replaces the current library buffer with the contents of the chosen *.samlib file.
void Widget::on_loadLibraryBtn_clicked()
{
    QString file_name = QFileDialog::getOpenFileName(this,tr("load SAM library"),
                       lib_folder.path(),"SAM Library(*.samlib *.marlib)");
    if(QFile::exists(file_name)){
        view->LoadLibrary(file_name);
    }
}

/// @details Rescans the libraries folder in case files were added/removed outside the app.
void Widget::on_refreshLibrariesBtn_clicked()
{
    my_library_list_widget->clear();
    DetectLibraries();
}

/// @details Loads the newly-selected library file's contents into the current-library item view.
void Widget::on_libraryList_currentRowChanged(int current_row)
{
    QString file_name = "";
    int idx = my_library_list_widget->currentRow();
    if(idx>=0 && idx<my_library_list_widget->count()){
        QVariant buffer;
        buffer = my_library_list_widget->item(idx)->data(Qt::UserRole);
        file_name = qvariant_cast<QString>(buffer);
        if(QFile::exists(file_name)){
            view->LoadLibrary(file_name,0);
        }
    }

}

/// @details Removes the currently-selected item from the open library buffer.
void Widget::on_removeFromLibraryBtn_clicked()
{
    view->RemoveFromLibrary();
}

/**
 * @details Adds a new stickfigure layer populated from the selected library item
 * (PopulateLiveStickFigure() from the item's stored StickFigureData). Guards against a
 * click with nothing actually selected first, so an empty click can't add a stray blank
 * layer or dereference a nonexistent item.
 */
void Widget::on_addItemFromLibraryToSceneBtn_clicked()
{
    // get selected item
    int idx = my_current_library_widget->currentRow();
    // niente selezionato: controllato PRIMA di AddStick(), altrimenti un click a vuoto aggiungeva
    // comunque un layer vuoto indesiderato oltre a rischiare item(-1)->isSelected() in crash
    if(idx<0 || idx>=my_current_library_widget->count() || !my_current_library_widget->item(idx)->isSelected()){
        return;
    }
    StickFigure * added = AddStick();
    QListWidgetItem *itemToAdd = my_current_library_widget->item(idx);
    // estrai il dato utente salvato in esso: da Phase 2b la libreria contiene record dati
    QVariant  retrievedData = (itemToAdd->data(Qt::UserRole));
    StickFigureData* toAdd = qvariant_cast<StickFigureData*>(retrievedData);
    PopulateLiveStickFigure(added,*toAdd,true,true);
    for(StickData*s:added->stick_list){
        view->my_animation->CurrentFrame()->total_sticks.append(s);
    }
    view->AddHandles(added);
    added->linked_item->setData(Qt::DisplayRole,added->name);
    view->my_animation->UpdateSelection(added);
    my_stick_figure_widget_list->setCurrentRow(my_stick_figure_widget_list->row(added->linked_item));
    added->Refresh();
    //added->Refresh();
    //scene->update();
    //view->my_animation->CurrentFrame()->CurrentStickFigure()->LoadStickFigure(file_name)
}

/// @details Prompts for a new name and renames the double-clicked library entry: both the
/// widget row (DisplayRole) and the underlying StickFigureData (so the new name round-trips
/// when the library is saved back to disk).
void Widget::on_currentLibrary_itemDoubleClicked(QListWidgetItem *item)
{
    StickFigureData *figure_data = qvariant_cast<StickFigureData*>(item->data(Qt::UserRole));
    if(!figure_data)
        return;
    bool ok = false;
    QString text = QInputDialog::getText(this, tr("Rename library item"), tr("Name:"),
                                          QLineEdit::Normal, figure_data->name, &ok);
    if(!ok || text.isEmpty())
        return;
    figure_data->name = text;
    item->setData(Qt::DisplayRole, text);
}

/// @details Re-saves the open library buffer back to the *.samlib file it was loaded from.
void Widget::on_saveCurrentLibraryBtn_clicked()
{
    QString file_name = "";
    int idx = my_library_list_widget->currentRow();
    if(idx>=0 && idx<my_library_list_widget->count()){
        QVariant buffer;
        QListWidgetItem *item;
        item = my_library_list_widget->item(idx);
        buffer = item->data(Qt::UserRole);
        file_name = qvariant_cast<QString>(buffer);
        if(QFile::exists(file_name)){
            view->SaveLibrary(file_name);
            my_library_list_widget->clear();
            DetectLibraries();
        }
    }
}

/**
 * @details The five sliders of the "Stick Transform" tab, which act on every stick type (they
 * used to be the image panel's, and only IMAGE/POLYGON/TEXT listened). `sliderFlags.sliderHOffset`
 * coalesces an entire drag into one undo snapshot: the first valueChanged() of a drag takes it
 * (and raises the flag), every subsequent one during the same drag does not — sliderReleased()
 * lowers the flag again so the next drag starts its own snapshot. Same pattern repeats for every
 * transform slider below.
 */
void Widget::on_imgHOffsetSlider_valueChanged(int value)
{
    StickData*cs =  view->my_animation->CurrentFrame()->CurrentStick();
    if(cs == nullptr)
        return;
    if(!sliderFlags.sliderHOffset){
        view->StoreUndo(CMD_SIMPLE);
        sliderFlags.sliderHOffset = true;
    }
    img_h_offset_spinbox->setValue(value);
    EditedXf(cs).offset.setX(value);
    RefreshTransformed(cs);
}


/// @details Vertical counterpart of on_imgHOffsetSlider_valueChanged() — see its doc for the undo-coalescing pattern.
void Widget::on_imgVOfsetSlider_valueChanged(int value)
{
    StickData*cs =  view->my_animation->CurrentFrame()->CurrentStick();
    if(cs == nullptr)
        return;
    if(!sliderFlags.sliderVOffset){
        view->StoreUndo(CMD_SIMPLE);
        sliderFlags.sliderVOffset = true;
    }
    img_v_offset_spinbox->setValue(value);
    EditedXf(cs).offset.setY(value);
    RefreshTransformed(cs);
}

/// @details Maps a scale slider's signed range onto a >0 scale factor: shrinking below 1 on the
/// negative side instead of going negative. Animation::UpdateSliders() echoes back its inverse.
static float SliderScale(int value)
{
    return value > 0 ? (float)value/10+1 : 1/((float)(-value)/10+1);
}

/// @details Width-scale counterpart of on_imgHOffsetSlider_valueChanged() — across the stick.
void Widget::on_imgWSlider_valueChanged(int value)
{
    StickData*cs =  view->my_animation->CurrentFrame()->CurrentStick();
    if(cs == nullptr)
        return;
    if(!sliderFlags.sliderWScale){
        view->StoreUndo(CMD_SIMPLE);
        sliderFlags.sliderWScale = true;
    }
    img_width_spinbox->setValue(value);
    EditedXf(cs).scale.setX(SliderScale(value));
    RefreshTransformed(cs);
}

/// @details Height-scale counterpart of on_imgWSlider_valueChanged() — along the stick.
void Widget::on_imgHSlider_valueChanged(int value)
{
    StickData*cs =  view->my_animation->CurrentFrame()->CurrentStick();
    if(cs == nullptr)
        return;
    if(!sliderFlags.sliderHScale){
        view->StoreUndo(CMD_SIMPLE);
        sliderFlags.sliderHScale = true;
    }
    img_height_spinbox->setValue(value);
    EditedXf(cs).scale.setY(SliderScale(value));
    RefreshTransformed(cs);
}

/// @details Rotation counterpart of on_imgHOffsetSlider_valueChanged(): turns the shape about the stick's origin.
void Widget::on_imgRotationSlider_valueChanged(int value)
{
    StickData*cs =  view->my_animation->CurrentFrame()->CurrentStick();
    if(cs == nullptr)
        return;
    if(!sliderFlags.sliderRot){
        view->StoreUndo(CMD_SIMPLE);
        sliderFlags.sliderRot = true;
    }
    img_rotation_spinbox->setValue(value);
    EditedXf(cs).angle = value;
    RefreshTransformed(cs);
}

/// @details The set the "Stick Transform" tab is showing: Local or Global.
StickXf &Widget::EditedXf(StickData *cs) const
{
    return transform_mode_bar->currentIndex() == 1 ? cs->global_xf : cs->local_xf;
}

/**
 * @details Repaints exactly what a Stick Transform edit moved: the stick alone for a local one, the
 * stick and its descendants (`children` is already the flattened list) for a global one. The
 * sliders used to refresh the whole figure — a bounding rect, and for a text stick a whole text
 * layout, per stick per slider tick — to move one shape.
 */
void Widget::RefreshTransformed(StickData *cs)
{
    if(cs->view)
        cs->view->Refresh(1);
    if(transform_mode_bar->currentIndex() == 1)
        for(StickData *s : cs->children)
            if(s->view)
                s->view->Refresh(1);
}

/// @details One undo step, and none when the set is already at rest, like a flip toggle.
void Widget::ResetTransform()
{
    StickData *cs = view->my_animation->CurrentFrame()->CurrentStick();
    if(cs == nullptr)
        return;
    StickXf &xf = EditedXf(cs);
    if(xf.IsIdentity())
        return;
    view->StoreUndo(CMD_SIMPLE);
    xf = StickXf();
    RefreshTransformed(cs);
    refresh_transform_panel(cs);
    view->my_animation->current_frame->UpdateIcon();
    if(view->viewport())
        view->viewport()->update(); // the displace tool's handles follow the shape
}

/// @details One undo step per toggle, like every other per-stick control of the panel.
void Widget::SetTransformFlip(bool horizontal, bool on)
{
    StickData *cs = view->my_animation->CurrentFrame()->CurrentStick();
    if(cs == nullptr)
        return;
    StickXf &xf = EditedXf(cs);
    bool &flip = horizontal ? xf.flip_h : xf.flip_v;
    if(flip == on)
        return;
    view->StoreUndo(CMD_SIMPLE);
    flip = on;
    RefreshTransformed(cs);
    view->my_animation->current_frame->UpdateIcon();
}

/**
 * @details These five spinboxes are the numeric-entry twin of the sliders above —
 * mirroring the typed value onto the slider is what actually applies it, since the
 * sliders' own valueChanged() handlers hold the undo/property-update logic.
 */
void Widget::on_imgHOffsetSpinbox_valueChanged(int arg1)
{
    img_h_offset_slider->setValue(img_h_offset_spinbox->value());
}

/// @details See on_imgHOffsetSpinbox_valueChanged() — mirrors onto the vertical-offset slider.
void Widget::on_imgVOffsetSpinbox_valueChanged(int arg1)
{
    img_v_offset_slider->setValue(img_v_offset_spinbox->value());
}

/// @details See on_imgHOffsetSpinbox_valueChanged() — mirrors onto the width-scale slider.
void Widget::on_imgWidthSpinbox_valueChanged(int arg1)
{
    img_width_slider->setValue(img_width_spinbox->value());
}

/// @details See on_imgHOffsetSpinbox_valueChanged() — mirrors onto the height-scale slider.
void Widget::on_imgHeightSpinbox_valueChanged(int arg1)
{
    img_height_slider->setValue(img_height_spinbox->value());
}

/// @details See on_imgHOffsetSpinbox_valueChanged() — mirrors onto the rotation slider.
void Widget::on_imgRotationSpinbox_valueChanged(int arg1)
{
    img_rotation_slider->setValue(img_rotation_spinbox->value());
}
namespace {

/**
 * @details Which Widget::StyleKind an existing brush reads as, used to keep a type combo
 * showing what the current fill/stroke actually is even when the choice came from the two
 * historical colour buttons or from the asynchronous pattern picker. Qt has one texture
 * style for both a .pat tile and an imported image, so either reads back as STYLE_PATTERN
 * — the distinction only ever mattered for choosing which chooser to open.
 */
int KindOfBrush(const QBrush &brush)
{
    switch(brush.style()){
    case Qt::NoBrush:                return Widget::STYLE_NONE;
    case Qt::TexturePattern:         return Widget::STYLE_PATTERN;
    case Qt::LinearGradientPattern:  return Widget::STYLE_LINEAR;
    case Qt::RadialGradientPattern:  return Widget::STYLE_RADIAL;
    default:                         return Widget::STYLE_SOLID;
    }
}

/**
 * @details A Qt::TexturePattern brush whose tile paints @p tile_size scene pixels along its
 * longer side, via the brush TRANSFORM rather than by resampling the QImage: the transform
 * is part of what QDataStream writes for a QBrush, so the size survives save/load with no
 * new field, and the tile keeps its full resolution for when the figure is scaled up or the
 * animation is exported at a larger size.
 *
 * The scaling exists because the two sources of a texture — a Photoshop .pat pack and an
 * arbitrary image file — are both authored at sizes one or two orders of magnitude larger
 * than a stick. Painted 1:1 they show one flat crop of themselves, which reads as a plain
 * colour rather than as a pattern.
 */
QBrush TextureBrush(const QImage &tile, int tile_size)
{
    QBrush brush(tile);
    const int longest = qMax(tile.width(), tile.height());
    if(longest > 0 && tile_size > 0)
        brush.setTransform(QTransform::fromScale(qreal(tile_size)/longest,
                                                 qreal(tile_size)/longest));
    return brush;
}

} // namespace

/**
 * @details The entries are identical for the two groups because the target is identical: a
 * QBrush, whether it ends up in StickData::brush or inside StickData::pen. Both combos are
 * inserted at position 0 of their group's existing layout — verticalLayout_16 for "Fill",
 * verticalLayout_15 for "Border" — so the type reads above the swatch that shows it.
 */
void Widget::BuildStyleCombos()
{
    const QList<QPair<QString, int>> entries = {
        { tr("Solid"),           STYLE_SOLID   },
        { tr("Pattern"),         STYLE_PATTERN },
        { tr("Linear gradient"), STYLE_LINEAR  },
        { tr("Radial gradient"), STYLE_RADIAL  },
        { tr("Image"),           STYLE_IMAGE   },
        { tr("None"),            STYLE_NONE    } };

    fill_type_combo = new QComboBox(ui->groupBox_4);
    stroke_type_combo = new QComboBox(ui->groupBox);
    fill_type_combo->setObjectName("fillTypeCombo");
    stroke_type_combo->setObjectName("strokeTypeCombo");
    for(QComboBox *combo : { fill_type_combo, stroke_type_combo }){
        for(const QPair<QString, int> &entry : entries)
            combo->addItem(entry.first, entry.second);
        combo->setToolTip(tr("What this is painted with. Pattern opens the pattern library, "
                             "the gradients open the gradient editor, Image loads a file."));
    }
    // solo il CONTORNO: un pennello si timbra lungo un percorso, e un riempimento non ne ha uno
    stroke_type_combo->insertItem(stroke_type_combo->count() - 1, tr("Brush"), STYLE_BRUSH);
    stroke_type_combo->setToolTip(stroke_type_combo->toolTip() + tr(" Brush stamps a brush tip "
                                  "along the outline, using the same library as freehand draw."));
    ui->verticalLayout_16->insertWidget(0, fill_type_combo);
    ui->verticalLayout_15->insertWidget(0, stroke_type_combo);

    // una casella per gruppo (spec): la freccia del riempimento e quella del contorno si
    // accendono separatamente, perché con entrambe accese si sovrappongono e a volte se ne
    // vuole muovere una sola
    fill_texture_arrow_check = new QCheckBox(tr("Show texture handle"), ui->groupBox_4);
    stroke_texture_arrow_check = new QCheckBox(tr("Show texture handle"), ui->groupBox);
    fill_texture_arrow_check->setObjectName("fillTextureArrowCheck");
    stroke_texture_arrow_check->setObjectName("strokeTextureArrowCheck");
    for(QCheckBox *box : { fill_texture_arrow_check, stroke_texture_arrow_check })
        box->setToolTip(tr("Draws an arrow on the selected stick for this texture: drag its "
                           "tail to move the texture, its tip to rotate and scale it."));
    ui->verticalLayout_16->insertWidget(1, fill_texture_arrow_check);
    ui->verticalLayout_15->insertWidget(1, stroke_texture_arrow_check);
    connect(fill_texture_arrow_check, &QCheckBox::toggled, this, [this](bool on){
        view->show_fill_texture_arrow = on;
        if(view->viewport()) view->viewport()->update(); // le frecce vivono nel foreground
    });
    connect(stroke_texture_arrow_check, &QCheckBox::toggled, this, [this](bool on){
        view->show_stroke_texture_arrow = on;
        if(view->viewport()) view->viewport()->update();
    });

    // un solo interruttore per riempimento E contorno, perché StickData::brush_follows_stick
    // è un solo campo: sta sopra i due gruppi, non dentro uno dei due
    brush_follows_check = new QCheckBox(tr("Texture follows stick"), ui->groupBox_3);
    brush_follows_check->setObjectName("brushFollowsCheck");
    brush_follows_check->setChecked(view->my_brush_follows_stick);
    brush_follows_check->setToolTip(tr("On: a pattern, gradient or image rotates, moves and "
                                      "stretches with the stick. Off: it stays put in the "
                                      "scene and the stick moves over it."));
    ui->verticalLayout_20->insertWidget(0, brush_follows_check);
    // si applica subito allo stick selezionato (come gli altri controlli per-stick), e resta
    // come stato corrente per i prossimi stick disegnati e per i bottoni "applica"
    connect(brush_follows_check, &QCheckBox::toggled, this, [this](bool on){
        view->my_brush_follows_stick = on;
        if(view->my_animation->current_frame == nullptr)
            return;
        StickData *current = view->my_animation->CurrentFrame()->CurrentStick();
        if(current == nullptr)
            return;
        // a vector stick's current shape, otherwise the stick (StickData::Paint())
        const StickData::PaintRef paint = current->Paint(view->my_animation->CurrentVectorShape(current));
        if(*paint.brush_follows_stick == on)
            return;
        view->StoreUndo(CMD_SIMPLE);
        StickGraphicsItem::SetPaintFollows(current, paint, on); // the texture stays where it is
        if(current->view)
            current->view->Refresh(0);
        if(view->my_animation->CurrentFrame()->CurrentStickFigure())
            view->my_animation->CurrentFrame()->CurrentStickFigure()->UpdateIcon();
    });

    // la ripetizione della tile, accanto all'ancoraggio: stessa forma, stesso motivo per cui è
    // qui e non solo dentro TextureOptionsDialog — il flag è per-stick e appiccicoso, e da lì
    // finiva addosso a ogni riempimento successivo (un pattern preso dalla libreria compreso,
    // che non aveva alcun controllo per rimetterlo a posto)
    texture_tiled_check = new QCheckBox(tr("Tile texture"), ui->groupBox_3);
    texture_tiled_check->setObjectName("textureTiledCheck");
    texture_tiled_check->setChecked(view->my_texture_tiled);
    texture_tiled_check->setToolTip(tr("On: the tile repeats to cover the shape. Off: one single "
                                       "instance is painted, wherever its scale, angle and offset "
                                       "put it. Fill only — a stroke always repeats."));
    ui->verticalLayout_20->insertWidget(1, texture_tiled_check);
    connect(texture_tiled_check, &QCheckBox::toggled, this, [this](bool on){
        view->my_texture_tiled = on;
        if(view->my_animation->current_frame == nullptr)
            return;
        StickData *current = view->my_animation->CurrentFrame()->CurrentStick();
        if(current == nullptr)
            return;
        bool &tiled = *current->Paint(view->my_animation->CurrentVectorShape(current)).texture_tiled;
        if(tiled == on)
            return;
        view->StoreUndo(CMD_SIMPLE);
        tiled = on;
        if(current->view)
            current->view->Refresh(0);
        if(view->my_animation->CurrentFrame()->CurrentStickFigure())
            view->my_animation->CurrentFrame()->CurrentStickFigure()->UpdateIcon();
    });

    // activated e non currentIndexChanged: il selettore si apre solo su scelta dell'utente,
    // non quando ApplyStyleBrush() riallinea la combo a un brush appena impostato
    // replace=true: scegliere un tipo dalla combo È assegnare un riempimento nuovo, che
    // sostituisce il precedente per intero (vedi ChooseStyle())
    connect(fill_type_combo, &QComboBox::activated, this,
            [this](int){ ChooseStyle(true, fill_type_combo->currentData().toInt(), true); });
    connect(stroke_type_combo, &QComboBox::activated, this,
            [this](int){ ChooseStyle(false, stroke_type_combo->currentData().toInt(), true); });

    // "Colorize" under the fill type, only while the fill is a texture (ApplyStyleBrush() shows
    // it). Built last so the samctl Class[i] addresses of the widgets above do not shift.
    colorize_row = new QWidget(ui->groupBox_4);
    colorize_row->setObjectName("colorizeRow");
    QHBoxLayout *colorize_layout = new QHBoxLayout(colorize_row);
    colorize_layout->setContentsMargins(0, 0, 0, 0);
    colorize_check = new QCheckBox(tr("Colorize"), colorize_row);
    colorize_check->setObjectName("colorizeCheck");
    colorize_check->setToolTip(tr("Recolours the pattern or image: its dark pixels take the chosen "
                                  "colour, its light ones stay light."));
    colorize_color_btn = new QPushButton(colorize_row);
    colorize_color_btn->setObjectName("colorizeColorBtn");
    colorize_color_btn->setFixedSize(20, 20);
    colorize_color_btn->setToolTip(tr("Colour used by Colorize"));
    colorize_layout->addWidget(colorize_check);
    colorize_layout->addWidget(colorize_color_btn);
    colorize_layout->addStretch();
    ui->verticalLayout_16->insertWidget(1, colorize_row);
    auto show_color = [this]{
        QPixmap swatch(14, 14);
        swatch.fill(colorize_color);
        colorize_color_btn->setIcon(QIcon(swatch));
    };
    show_color();
    connect(colorize_check, &QCheckBox::toggled, this, [this]{ RetintTexture(); });
    connect(colorize_color_btn, &QPushButton::clicked, this, [this, show_color]{
        const QColor color = QColorDialog::getColor(colorize_color, this, tr("Colorize"));
        if(!color.isValid())
            return;
        colorize_color = color;
        show_color();
        if(colorize_check->isChecked())
            RetintTexture();
        else
            colorize_check->setChecked(true); // picking a colour means "use it" (toggled retints)
    });
    colorize_row->setVisible(view->my_brush.style() == Qt::TexturePattern);

    // the swatches shrink with their buttons (25..50 px): eventFilter() repaints them on resize
    ui->selectBrushColorBtn->setToolTip(tr("Fill: click to edit"));
    ui->chooseColorBtn->setToolTip(tr("Border: click to edit"));
    ui->selectBrushColorBtn->installEventFilter(this);
    ui->chooseColorBtn->installEventFilter(this);
    RefreshStyleSwatch(true);
    RefreshStyleSwatch(false);
}

/// @details Only watches the two style swatch buttons (installed in BuildStyleCombos()).
bool Widget::eventFilter(QObject *watched, QEvent *event)
{
    if(event->type() == QEvent::Resize){
        if(watched == ui->selectBrushColorBtn)
            RefreshStyleSwatch(true);
        else if(watched == ui->chooseColorBtn)
            RefreshStyleSwatch(false);
    }
    return QWidget::eventFilter(watched, event);
}

/// @details The tint is baked into the tile's pixels (ColorizeTile()), so the stick fill, the
/// draw-mode stencil and save/load all carry it with nothing new. texture_source keeps the tile as
/// picked, so another colour or switching Colorize off starts from the original.
void Widget::RetintTexture()
{
    if(view->my_brush.style() != Qt::TexturePattern || texture_source.isNull())
        return;
    QBrush brush = view->my_brush;
    const QImage tile = colorize_check->isChecked() ? ColorizeTile(texture_source, colorize_color)
                                                    : texture_source;
    brush.setTextureImage(tile);
    brush.setTransform(view->my_brush.transform()); // the tile's scale and placement...
    brush.setColor(view->my_brush.color());         // ...and its opacity (the colour's alpha)
    texture_tinted_key = tile.cacheKey();
    view->my_brush = brush;
    RefreshStyleSwatch(true);
}

/**
 * @details Two rearrangements of widgets that already exist, so every signal, tooltip and
 * per-stick enablement path (Animation::UpdateSliders()/UpdateStyleControls()) is untouched.
 * The four texture check boxes sat in three different layouts although they are one thing —
 * how the paint is displayed — hence one "Display options" group, in the same tab as the two
 * groups they act on. "Depth" moves into a tab of its own because its 250 px sat UNDER Fill
 * and Border: the column was taller than a small screen and the rest of it fell off the
 * window. In a tab it costs the height of the taller page instead of the sum.
 */
void Widget::BuildStyleTabs()
{
    QGroupBox *display_group = new QGroupBox(tr("Display options"), ui->groupBox_3);
    QVBoxLayout *display_col = new QVBoxLayout(display_group);
    display_col->setContentsMargins(4, 10, 4, 4);
    display_col->setSpacing(2);
    // due caselle omonime nello stesso gruppo non si distinguerebbero più: finora il gruppo
    // che le conteneva diceva a quale delle due frecce si riferissero
    fill_texture_arrow_check->setText(tr("Fill texture handle"));
    stroke_texture_arrow_check->setText(tr("Border texture handle"));
    for(QCheckBox *box : { brush_follows_check, texture_tiled_check,
                           fill_texture_arrow_check, stroke_texture_arrow_check })
        display_col->addWidget(box); // riparenta, e questo le toglie dal layout precedente

    style_tabs = new QTabWidget(ui->groupBox_3);
    QWidget *paint_tab = new QWidget(style_tabs);
    QVBoxLayout *paint_col = new QVBoxLayout(paint_tab);
    paint_col->setContentsMargins(0, 0, 0, 0);
    paint_col->addWidget(ui->groupBox_4); // "Fill"
    paint_col->addWidget(ui->groupBox);   // "Border"
    paint_col->addWidget(display_group);
    paint_col->addStretch(); // come il vecchio spacer di coda: i gruppi restano alti quanto serve
    QWidget *depth_tab = new QWidget(style_tabs);
    QVBoxLayout *depth_col = new QVBoxLayout(depth_tab);
    depth_col->setContentsMargins(0, 0, 0, 0);
    depth_col->addWidget(ui->groupBox_13); // "Depth"
    depth_col->addStretch();
    // Paint scorre per conto suo, come la pagina immagini della colonna strumenti: una
    // QTabWidget è alta quanto la sua pagina più alta, e Paint (~600 px) dava la sua altezza
    // anche a Depth, i cui bottoni non avevano così mai bisogno di rimpicciolirsi
    QScrollArea *paint_scroll = new QScrollArea(style_tabs);
    paint_scroll->setWidget(paint_tab);
    paint_scroll->setWidgetResizable(true);
    // etichette corte: la colonna è larga 150 px, con nomi più lunghi la barra delle tab
    // passerebbe alle frecce di scorrimento
    style_tabs->addTab(paint_scroll, tr("Paint"));
    style_tabs->addTab(depth_tab, tr("Depth"));
    style_tabs->setTabToolTip(0, tr("Fill and border"));
    // stretch: tutto lo spazio in più va alle tab, non allo spacer che resta in coda al .ui
    ui->verticalLayout_20->insertWidget(0, style_tabs, 1);
}

/// @details Everything the freehand brush is made of: its paint, its numbers and the tip library. The
/// numbers are pairs with the caption above the field, as beside it two would not fit the narrow column.
void Widget::BuildBrushTab()
{
    QWidget *page = new QWidget;
    QVBoxLayout *col = new QVBoxLayout(page);
    col->setContentsMargins(2, 3, 2, 3);
    col->setSpacing(4);

    // the paint: a second view of the Fill of the Paint tab, which is what DrawBrush() and the bucket
    // use. RefreshStyleSwatch() keeps both in step
    brush_type_combo = new QComboBox(page);
    brush_type_combo->setObjectName("drawFillTypeCombo");
    brush_type_combo->setModel(fill_type_combo->model());
    brush_type_combo->setToolTip(fill_type_combo->toolTip());
    brush_color_btn = NewIconButton(page, QIcon(), tr("Brush colour"),
                                    tr("Brush colour: click to edit (the same as Fill in the Paint tab)"));
    brush_color_btn->setObjectName("drawFillColorBtn");
    QHBoxLayout *paint_row = new QHBoxLayout();
    paint_row->addWidget(brush_type_combo, 1);
    paint_row->addWidget(brush_color_btn);
    col->addLayout(paint_row);
    connect(brush_type_combo, &QComboBox::activated, this, [this]{
        ChooseStyle(true, brush_type_combo->currentData().toInt(), true);
        brush_type_combo->setCurrentIndex(fill_type_combo->currentIndex()); // a cancelled dialog changed nothing
    });
    connect(brush_color_btn, &QToolButton::clicked, this, &Widget::on_selectBrushColorBtn_clicked);
    RefreshStyleSwatch(true);

    QWidget *options = new QWidget(page);
    // .QWidget: the window's stylesheet draws a border around every plain widget, so around each cell
    options->setStyleSheet(".QWidget { border: none; } QLabel, QCheckBox { font-size: 8pt; }");
    QGridLayout *grid = new QGridLayout(options);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setHorizontalSpacing(4);
    grid->setVerticalSpacing(2);
    grid->setColumnStretch(0, 1);
    grid->setColumnStretch(1, 1);
    col->addWidget(options);
    auto add_cell = [options, grid]{
        QWidget *cell = new QWidget(options);
        QVBoxLayout *cell_col = new QVBoxLayout(cell);
        cell_col->setContentsMargins(0, 0, 0, 0);
        cell_col->setSpacing(0);
        const int i = grid->count();
        grid->addWidget(cell, i / 2, i % 2);
        return cell;
    };
    QList<QPair<QSpinBox*, const int*>> controls; // each with the MyView value it shows
    auto add_spin = [&](const char *name, const QString &label, int min, int max, int *value,
                        const QString &suffix, const QString &tip){
        QSpinBox *spin = AddOptionSpin(add_cell(), name, label, min, max, value, tip, suffix);
        controls << qMakePair(spin, value);
        return spin;
    };
    add_spin("drawSizeSpin", tr("Size"), 1, 500, &view->draw_brush_size, QString(),
        tr("Brush diameter ({brushSize}+drag left or right on the canvas changes it too)"));
    add_spin("drawOpacitySpin", tr("Opacity"), 0, 100, &view->draw_brush_opacity, tr("%"),
        tr("Opacity of each dab ({brushOpacity}+drag left or right on the canvas changes it too)"));
    // built-in round tip, "Photoshop-style" parameters: hardness and roundness are baked
    // into the stamp (rebuild_round() below regenerates it), the angle is applied to the stamp
    // and also holds for imported .abr brushes
    QSpinBox *hard_spin = add_spin("drawHardnessSpin", tr("Hardness"), 0, 100, &view->draw_brush_hardness, tr("%"),
        tr("Built-in round brush: 100% = hard edge, 0% = fully feathered"));
    QSpinBox *roundness_spin = add_spin("drawRoundnessSpin", tr("Roundness"), 1, 100, &view->draw_brush_roundness, tr("%"),
        tr("Built-in round brush: 100% = circle, lower = flatter ellipse"));
    // % of the dab diameter between one stamp and the next along the stroke. Past
    // 100% the dabs separate: the scale goes up to 1000% for dotted strokes
    add_spin("drawSpacingSpin", tr("Spacing"), 1, 1000, &view->draw_brush_spacing, tr("%"),
        tr("Distance between one dab and the next, in % of the brush size (over 100% = dotted)"));
    add_spin("drawAngleSpin", tr("Angle"), -180, 180, &view->draw_brush_angle,
        QString(QChar(0xB0)), tr("Tip rotation")); // the degree sign, without depending on the source encoding
    // from here on the widest cells, the eraser's and the pen's, are both in the left column: that is
    // what lets the page fit the Style column at its default width, vertical scroll bar included.
    // Softness feathers the eraser's rim on top of whatever tip is chosen
    add_spin("drawEraserSoftnessSpin", tr("Eraser softness"), 0, 100, &view->draw_eraser_softness, tr("%"),
        tr("0% = the eraser cuts with the tip's own edge, 100% = fully feathered"));
    add_spin("drawSizeJitterSpin", tr("Size jitter"), 0, 100, &view->draw_brush_size_jitter, tr("%"),
        tr("Random per-dab size reduction (0% = every dab at the set size)"));
    // pen pressure modulation: two independent checkboxes (size/opacity), both on by default
    QWidget *pressure_cell = add_cell();
    auto add_pressure = [pressure_cell](const char *name, const QString &label, bool *value, const QString &tip){
        QCheckBox *check = new QCheckBox(label, pressure_cell);
        check->setObjectName(name);
        check->setChecked(*value);
        check->setToolTip(tip);
        pressure_cell->layout()->addWidget(check);
        connect(check, &QCheckBox::toggled, check, [value](bool on){ *value = on; });
    };
    add_pressure("drawPressureSizeCheck", tr("Pen size"), &view->draw_pressure_size, tr("Pen pressure drives size"));
    add_pressure("drawPressureOpacityCheck", tr("Pen opacity"), &view->draw_pressure_opacity, tr("Pen pressure drives opacity"));
    add_spin("drawAngleJitterSpin", tr("Angle jitter"), 0, 100, &view->draw_brush_angle_jitter, tr("%"),
        tr("Random per-dab rotation (100% = anywhere in the full circle)"));

    // brush folder: the same one registered by CreatePaths(), next to Libraries/myStickFigures.
    // The grid (.abr collections, previews, import) is BrushPicker, shared with the brush
    // border of the Paint tab: only the controls that write MyView's drawing
    // state stay here, which a border doesn't have.
    BrushPicker *brush_picker = new BrushPicker(brush_folder.path(), page);
    brush_picker->setObjectName("drawBrushPicker");
    col->addWidget(brush_picker, 1);

    // copies MyView's brush state back into the controls (after a preset), without
    // triggering their connects: regenerating the tip in the middle of
    // currentItemChanged would delete the item that just triggered it
    auto sync_controls = [controls]{
        for(const auto &c : controls){
            QSignalBlocker mute(c.first);
            c.first->setValue(*c.second);
        }
    };
    connect(brush_picker, &BrushPicker::brushChosen, this,
            [this](const QImage &stamp){ view->draw_brush_stamp = stamp; });
    // the grid fills itself in its own constructor, so the brushChosen of the initial
    // selection already fired before this connect: fetch the current tip by hand,
    // otherwise it would stay the one set by MyView's constructor until a click
    view->draw_brush_stamp = brush_picker->CurrentStamp();
    connect(brush_picker, &BrushPicker::presetChosen, this,
            [this, sync_controls](const BrushPreset &p){
        view->draw_brush_size = p.size;
        view->draw_brush_opacity = p.opacity;
        view->draw_brush_spacing = p.spacing;
        view->draw_brush_hardness = p.hardness;
        view->draw_brush_roundness = p.roundness;
        view->draw_brush_size_jitter = p.size_jitter;
        view->draw_brush_angle_jitter = p.angle_jitter;
        view->draw_brush_angle = p.angle;
        sync_controls();
    });
    // the vector smudge's Size and Opacity write the same brush state (BuildVectorPanel())
    connect(view, &MyView::DrawModeChanged, this, sync_controls);
    connect(view, &MyView::BrushAdjusted, this, sync_controls);
    // what "Save brush" stores along with the tip: the drawing state as it is
    // now, so a tweaked tip comes back next session with its numbers
    brush_picker->SetParamsProvider([this]{
        BrushPreset p;
        p.size = view->draw_brush_size;
        p.opacity = view->draw_brush_opacity;
        p.spacing = view->draw_brush_spacing;
        p.hardness = view->draw_brush_hardness;
        p.roundness = view->draw_brush_roundness;
        p.size_jitter = view->draw_brush_size_jitter;
        p.angle_jitter = view->draw_brush_angle_jitter;
        p.angle = view->draw_brush_angle;
        return p;
    });

    // hardness/roundness: regenerate the selected tip in place (stamp + preview),
    // without repopulating the list, otherwise tweaking a preset's hardness would
    // have moved the selection back to "Round". Nothing to regenerate on .abr
    // collections: the stamp is the file's. AddOptionSpin() connected the value first.
    for(QSpinBox *spin : { hard_spin, roundness_spin })
        connect(spin, QOverload<int>::of(&QSpinBox::valueChanged), this, [this, brush_picker]{
            brush_picker->RebuildBuiltIn(view->draw_brush_hardness, view->draw_brush_roundness,
                                         view->draw_brush_size, view->draw_brush_opacity);
        });

    QScrollArea *scroll = new QScrollArea(style_tabs);
    scroll->setObjectName("drawBrushTab");
    // Qt counts the top margin of the window's QFrame rule on every side: a 12 px strip stayed unused
    scroll->setStyleSheet("#drawBrushTab { margin: 0px; }");
    scroll->setWidget(page);
    scroll->setWidgetResizable(true);
    // the Style column's default width: the page must not widen it, and a narrow window
    // (BottomRowSplitter::resizeEvent()) must not take it below what the page needs
    scroll->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    scroll->setMinimumWidth(162);
    brush_tab = scroll;
    style_tabs->setTabVisible(style_tabs->addTab(brush_tab, tr("Brush")), false);
    // painting starts: its options come up, even if the user left the tab since selecting the stick
    connect(view, &MyView::DrawModeChanged, this, [this](bool active){
        if(!active || view->MorphStick() == nullptr)
            return;
        ShowBrushTab(true);
        if(style_tabs->currentWidget() != brush_tab)
            tab_before_brush = style_tabs->currentIndex();
        style_tabs->setCurrentWidget(brush_tab);
    });
}

/// @details Called with every selection change (BottomRowSplitter::SyncModeTools()). Left to itself
/// QTabWidget would replace a hidden current tab with its neighbour, Depth. The tab becomes current
/// only as it appears: the calls that follow (an undo, an edit) leave the user on the tab they picked.
void Widget::ShowBrushTab(bool shown)
{
    const int index = style_tabs->indexOf(brush_tab);
    if(style_tabs->isTabVisible(index) == shown)
        return;
    const int current = style_tabs->currentIndex();
    style_tabs->setTabVisible(index, shown);
    if(shown){
        tab_before_brush = current;
        style_tabs->setCurrentIndex(index);
    }
    else if(current == index)
        style_tabs->setCurrentIndex(tab_before_brush);
}

namespace {

/**
 * @brief The bottom row's splitter: when the window narrows, the side columns give up their
 *        spare width before the canvas shrinks, and when it widens they get it back first.
 * @details With the canvas as the only stretch factor, QSplitter hands every change of width
 * to the canvas until the canvas reaches its minimum. So narrowing the window crushed the canvas
 * while the tools column kept a hundred pixels it didn't need. No stretch factor can express
 * the rule, since a stretch factor applies to growing as well. A column's spare width is what
 * it has beyond what its content needs. It grows back up to `preferred`: its starting width, or
 * the width the user last dragged it to. Below the columns' needs QSplitter's own rule applies
 * again: the canvas shrinks to its minimum, then the columns scroll.
 *
 * The tools column also widens, from the canvas, until the tabs of ANY stick type show instead
 * of the scroll arrows, but only while the canvas still fits 130% of the frame's on-screen
 * width, and never past what the tabs need. That runs when the window appears and on a resize,
 * never on a selection (which would move the canvas), and stops for good once the user drags
 * that column's handle.
 */
class BottomRowSplitter : public QSplitter
{
public:
    explicit BottomRowSplitter(QWidget *parent) : QSplitter(Qt::Horizontal, parent)
    {
        connect(this, &QSplitter::splitterMoved, this, [this](int, int index){
            preferred = sizes();
            tools_dragged |= index == 1; // handle 1 is the tools column's right edge
        });
        fit_timer.setSingleShot(true);
        connect(&fit_timer, &QTimer::timeout, this, [this]{
            if(CanvasBusy()){
                fit_timer.start(100);
                return;
            }
            SyncModeTools();
        });
    }
    QList<int> preferred; ///< per widget, as sizes(); the canvas's entry is not used
    static constexpr int CANVAS = 1;
    QTabWidget *tools_tabs = nullptr; ///< the tools column's tabs, watched by eventFilter()
    MyView *canvas = nullptr;         ///< the view showing my_rect
    QStackedWidget *mode_tools = nullptr; ///< Widget::mode_tools, at the right of the Draw Tools group
    std::function<void(bool)> show_brush_tab; ///< Widget::ShowBrushTab()
    QTimer fit_timer;                 ///< runs SyncModeTools() once events settle

    /// A tab inserted into or removed from `tools_tabs` posts it a LayoutRequest.
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if(event->type() == QEvent::LayoutRequest)
            fit_timer.start(0);
        return QSplitter::eventFilter(watched, event);
    }

protected:
    /// Before the first paint, but with the children laid out and styled: the tabs can be measured.
    void showEvent(QShowEvent *event) override
    {
        QSplitter::showEvent(event);
        if(widest_tabs > 0)
            return;
        // the tabs every type has, plus the longest title Animation::UpdateTab() puts up for one
        QTabBar probe(tools_tabs);
        for(const char *title : { "Transform", "Trapezoid Editing", "Stick Transform", "Libraries", "Variations" })
            probe.addTab(title);
        probe.ensurePolished();
        widest_tabs = probe.sizeHint().width();
        QList<int> s = sizes();
        if(FitToolTabs(s))
            setSizes(s);
    }

    void resizeEvent(QResizeEvent *event) override
    {
        QList<int> s = sizes(); // still the ones from before the resize
        QSplitter::resizeEvent(event);
        const int delta = event->size().width() - event->oldSize().width();
        if(event->oldSize().width() < 0 || delta == 0 || preferred.size() != s.size())
            return;
        // narrowing takes each column's spare width, widening gives back what was taken
        QList<int> room(s.size(), 0);
        int total = 0;
        for(int i = 0; i < s.size(); i++){
            if(i == CANVAS)
                continue;
            QScrollArea *area = static_cast<QScrollArea*>(widget(i));
            const int need = area->widget()->minimumSizeHint().width()
                           + style()->pixelMetric(QStyle::PM_ScrollBarExtent);
            room[i] = qMax(0, delta < 0 ? s[i] - need : preferred[i] - s[i]);
            total += room[i];
        }
        const int moved = qMin(qAbs(delta), total);
        const int sign = delta < 0 ? -1 : 1;
        int left = moved;
        for(int i = 0; i < s.size() && total > 0; i++){
            const int share = int(qint64(moved) * room[i] / total); // in proportion to the spare width
            s[i] += sign * share;
            left -= share;
        }
        for(int i = 0; i < s.size() && left > 0; i++) // the rounding leftovers
            if(room[i] > 0){
                s[i] += sign;
                left--;
            }
        s[CANVAS] += delta - sign * moved;
        FitToolTabs(s);
        setSizes(s);
    }

private:
    bool tools_dragged = false;
    int widest_tabs = 0; ///< the tab bar's width for the stick type with the longest tabs, 0 = not shown yet

    /**
     * @brief Whether the panels must stay as they are for now: a button is down (the press that selects
     *        a stick may start a drag), a stick is between its two clicks, or the animation is playing.
     */
    bool CanvasBusy() const
    {
        const Frame *frame = canvas->my_animation->current_frame;
        return QGuiApplication::mouseButtons() != Qt::NoButton || canvas->play_back
            || (frame != nullptr && frame->current_stick_figure != nullptr
                && frame->current_stick_figure->draw_count != 0);
    }

    /// @brief Shows the palette of the selected stick's type, or none if that type has no tools, and the
    ///        Brush tab for a freehand one.
    void SyncModeTools()
    {
        const bool freehand = canvas->MorphStick() != nullptr;
        const bool shown = freehand || canvas->VectorStick() != nullptr;
        show_brush_tab(freehand);
        if(shown)
            mode_tools->setCurrentIndex(freehand ? 0 : 1);
        mode_tools->setVisible(shown);
    }

    /**
     * @brief Widens the tools column in `s`, taking the width from the canvas, until the tabs of
     *        every stick type show, or as far as the canvas still fits 130% of the frame's on-screen width.
     * @param s target sizes; the widgets themselves still have their current ones.
     * @return whether `s` changed.
     */
    bool FitToolTabs(QList<int> &s) const
    {
        // my_rect: a message box from the constructor's library load runs the timer before it exists
        if(tools_dragged || tools_tabs == nullptr || canvas == nullptr || my_rect == nullptr
           || s.size() <= CANVAS)
            return false;
        // the tab bar gets the tab widget's width from its own x on, so this is what the
        // column is short of (negative: what it has to spare)
        const QTabBar *bar = tools_tabs->tabBar();
        const int short_of = qMax(widest_tabs, bar->sizeHint().width()) - (tools_tabs->width() - bar->x());
        // ponytail: width only, since that's all the column takes; a short canvas doesn't block it
        const int viewport = canvas->viewport()->width() + s[CANVAS] - widget(CANVAS)->width();
        const int spare = viewport - qCeil(1.3 * canvas->mapFromScene(my_rect->sceneBoundingRect()).boundingRect().width());
        const int grow = qMin(widget(0)->width() + short_of - s[0], spare);
        if(grow <= 0)
            return false;
        s[0] += grow;
        s[CANVAS] -= grow;
        return true;
    }
};

} // namespace

/// @details The .ui fixes each side column's width, which together with the bottom frame's
/// old 600 px minimum height made the window unusable below roughly 1600x1000: the columns
/// could neither shrink nor scroll. The columns are moved, not rebuilt, so every `ui->`
/// pointer and connection stays valid.
void Widget::BuildResizableSidebars()
{
    const int scroll_bar = style()->pixelMetric(QStyle::PM_ScrollBarExtent);
    BottomRowSplitter *split = new BottomRowSplitter(ui->bottomframe);
    QList<int> sizes;
    auto add_column = [&](QWidget *column){
        // the .ui's fixed limits would stop the column both from widening and from scrolling:
        // with no explicit minimum the scroll area uses its content's
        column->setMinimumSize(0, 0);
        column->setMaximumWidth(QWIDGETSIZE_MAX);
        QScrollArea *area = new QScrollArea;
        area->setWidget(column);
        area->setWidgetResizable(true);
        area->setFrameShape(QFrame::NoFrame);
        split->addWidget(area);
        split->setCollapsible(split->count() - 1, false);
        // room for the vertical bar from the start, or its appearing would bring the
        // horizontal one along too
        sizes << column->sizeHint().width() + scroll_bar;
    };
    add_column(ui->toolsFrame);
    split->addWidget(ui->viewFrame);
    split->setCollapsible(1, false);
    // extra space goes to the canvas, not to the columns (which do give up their spare width
    // first: see BottomRowSplitter)
    split->setStretchFactor(1, 1);
    sizes << ui->viewFrame->sizeHint().width();
    add_column(ui->groupBox_3);
    add_column(ui->layersFrame);
    split->setSizes(sizes);
    split->preferred = sizes;
    split->tools_tabs = ui->toolsTabWidget;
    split->canvas = view;
    split->mode_tools = mode_tools;
    split->show_brush_tab = [this](bool shown){ ShowBrushTab(shown); };
    ui->toolsTabWidget->installEventFilter(split);
    // the palette follows the selected stick, and its type (an undone conversion)
    auto refit = [split]{ split->fit_timer.start(0); };
    connect(scene, &QGraphicsScene::selectionChanged, split, refit);
    connect(view, &MyView::UndoIndexChanged, split, refit);
    split->fit_timer.start(0); // once the window is shown and laid out
    // the default handles are invisible: a fixed line that lights up on hover shows where
    // to drag
    split->setObjectName("sidebarSplitter");
    split->setHandleWidth(7);
    // margin 0: with the app sheet's QFrame margin Qt leaves 12 px unused at a scroll area's right and bottom
    split->setStyleSheet("#sidebarSplitter > QScrollArea, #viewFrame, MyView { margin: 0px; }"
                         "#sidebarSplitter::handle { background: palette(mid); margin: 0 2px; }"
                         "#sidebarSplitter::handle:hover { background: palette(highlight); margin: 0; }");
    // la lista layer e il nome erano limitati alla larghezza fissa della loro colonna
    ui->stickLayerView->setMaximumWidth(QWIDGETSIZE_MAX);
    ui->stickFigureNameText->setMaximumWidth(QWIDGETSIZE_MAX);

    ui->horizontalLayout_4->addWidget(split);
    delete ui->groupBox_9; // vuoto: teneva solo la colonna strumenti e la tela
}

/// @details See the header. Every branch either applies a brush through ApplyStyleBrush()
/// or leaves the current one alone (a cancelled dialog must not change anything) — and since
/// ApplyStyleBrush() ASSIGNS the brush, one fill (or one stroke) at a time is all a stick can
/// have: picking a gradient over a pattern drops the tile, its placement and its tiling with it.
void Widget::ChooseStyle(bool for_fill, int kind, bool replace)
{
    switch(kind){
    case STYLE_NONE:
        ApplyStyleBrush(for_fill, QBrush(Qt::NoBrush));
        break;

    case STYLE_BRUSH: {
        if(for_fill)
            break;              // non è nella combo del riempimento: nulla da timbrare lungo
        if(!brush_stroke_dialog)
            brush_stroke_dialog = new BrushStrokeDialog(brush_folder.path(), this);
        // il pennello parte da quello dello stick selezionato, non dall'ultimo scelto: la
        // finestra è un editor del contorno che c'è, non un ricordo di quello di prima
        StickData *current = view->my_animation->current_frame == nullptr ? nullptr
                           : view->my_animation->CurrentFrame()->CurrentStick();
        BrushStroke seed = current != nullptr ? current->StrokeBrush() : view->my_stroke_brush;
        if(current == nullptr){
            // niente stick da cui leggere colore/spessore/opacità: quelli della penna corrente
            seed.color = view->my_pen.brush().color();
            seed.size = qMax(1.0, view->my_pen.widthF());
            seed.opacity = ReadPaintOpacity(view->my_pen.brush());
        }
        brush_stroke_dialog->Seed(seed);
        if(brush_stroke_dialog->exec() != QDialog::Accepted)
            break;
        view->my_stroke_brush = brush_stroke_dialog->Brush();
        if(view->my_stroke_brush.stamp.isNull())
            break;              // libreria vuota: non c'è alcuna punta da adottare
        // i dab sono tinti con il COLORE della penna, quindi la penna diventa la tinta unita che
        // la finestra ha scelto: un gradiente o una tile lì sotto non verrebbe più tracciato da
        // nessuno, e il colore deve poter cambiare senza passare da "Solid" (che butta il pennello)
        ApplyStyleBrush(false, QBrush(view->my_stroke_brush.color), STYLE_BRUSH);
        break;
    }

    case STYLE_SOLID: {
        const QBrush current = for_fill ? view->my_brush : view->my_pen.brush();
        QColor color = QColorDialog::getColor(current.color(), this,
                                             for_fill ? tr("Fill color") : tr("Stroke color"),
                                             QColorDialog::ShowAlphaChannel);
        if(!color.isValid())
            break;
        // l'opacità resta quella dello slider, come nei due handler storici che questo
        // ramo ha sostituito
        color.setAlphaF((for_fill ? brush_opacity_slider->value()
                                  : pen_opacity_slider->value()) / 100.0);
        ApplyStyleBrush(for_fill, QBrush(color));
        break;
    }

    case STYLE_LINEAR:
    case STYLE_RADIAL: {
        // una finestra per tipo, tenuta in vita: riaprirla riparte dall'ultimo gradiente
        GradientDialog *&dialog = (kind == STYLE_LINEAR) ? linear_gradient_dialog
                                                         : radial_gradient_dialog;
        if(!dialog)
            dialog = new GradientDialog(kind == STYLE_LINEAR ? GradientDialog::LINEAR
                                                             : GradientDialog::RADIAL, this);
        if(dialog->exec() == QDialog::Accepted)
            ApplyStyleBrush(for_fill, QBrush(dialog->Gradient()));
        break;
    }

    case STYLE_IMAGE: {
        QBrush current = for_fill ? view->my_brush : view->my_pen.brush();
        // replace: la scelta viene dalla combo, quindi è un riempimento NUOVO e va chiesta
        // l'immagine anche se una texture c'è già (un pattern è una texture come le altre: senza
        // questo, "Immagine" scivolava nelle opzioni della tile precedente senza sostituirla).
        // Il bottone della campionatura passa false e resta la strada per rivedere le opzioni.
        if(replace || current.style() != Qt::TexturePattern){
            // la prima cosa da chiedere è QUALE immagine, non come sistemarla — le opzioni
            // arrivano subito dopo, sull'immagine appena scelta
            const QString path = QFileDialog::getOpenFileName(this, tr("Fill image"), QString(),
                                     tr("Images (*.png *.jpg *.jpeg *.bmp *.gif *.tif *.tiff *.webp)"));
            if(path.isEmpty())
                break;
            const QImage image(path);
            if(image.isNull()){
                QMessageBox::warning(this, tr("Fill image"), tr("Cannot read %1.").arg(path));
                break;
            }
            // stessa scala dei pattern, e con lo stesso motivo: un'immagine da file è grande
            // uno o due ordini di grandezza più di uno stick
            current = TextureBrush(image, texture_tile_size);
        }
        if(!texture_options_dialog)
            texture_options_dialog = new TextureOptionsDialog(this);
        // il ritaglio a istanza singola vale solo per il RIEMPIMENTO: un contorno ritagliato a
        // una tile sarebbe un frammento di contorno, non un contorno
        texture_options_dialog->Seed(current, view->my_texture_tiled, for_fill);
        if(texture_options_dialog->exec() != QDialog::Accepted)
            break;
        const QBrush chosen = texture_options_dialog->Texture();
        if(chosen.style() != Qt::TexturePattern)
            break; // nessuna immagine: non c'è niente da applicare
        if(for_fill)
            view->my_texture_tiled = texture_options_dialog->Tiled();
        ApplyStyleBrush(for_fill, chosen, STYLE_IMAGE);
        break;
    }

    case STYLE_PATTERN:
        // l'unico ramo asincrono: la finestra resta aperta e richiama ApplyStyleBrush() a
        // ogni click, quindi il bersaglio va ricordato adesso
        pattern_target_is_fill = for_fill;
        if(!pattern_library){
            pattern_library = new PatternLibrary(pattern_folder.path(), this);
            connect(pattern_library, &PatternLibrary::patternChosen, this,
                    [this](const QImage &tile, int tile_size, int angle){
                texture_tile_size = tile_size; // vale anche per il prossimo riempimento a immagine
                QBrush brush = TextureBrush(tile, tile_size);
                brush.setTransform(brush.transform() * QTransform().rotate(angle));
                ApplyStyleBrush(pattern_target_is_fill, brush);
            });
            // doppio click / "Apply to stick": porta il brush corrente SULLO stick, la stessa
            // strada dei bottoni "applica" della colonna Style (undo incluso)
            connect(pattern_library, &PatternLibrary::patternApplied, this, [this]{
                view->SetGraphics(false, pattern_target_is_fill ? ATTRIBUTE_BRUSHCOLOR
                                                                : ATTRIBUTE_PENCOLOR);
            });
        }
        pattern_library->show();
        pattern_library->raise();
        // replace: picking the type IS the assignment (see the image branch). The window re-opens
        // with the last tile highlighted, so that tile must replace the gradient or colour now;
        // the swatch button passes false and only re-opens the window
        if(replace)
            pattern_library->ChooseCurrent();
        break;
    }
    // the combo already shows the entry the user clicked: when the chooser was cancelled, or had
    // nothing to give, it must go back to the paint that is still there
    SyncStyleCombo(for_fill);
}

/**
 * @details "No stroke" is stored as Qt::NoPen rather than as a pen holding an empty brush:
 * that is the form every paint engine and both foreign exporters already recognize
 * (StkFormat reads pen.style() == Qt::NoPen as thickness 0). Coming back out of NoPen
 * restores a solid line without touching any other pen style, in case one is ever added.
 */
void Widget::ApplyStyleBrush(bool for_fill, const QBrush &brush, int kind)
{
    if(for_fill){
        view->my_brush = brush;
    } else if(brush.style() == Qt::NoBrush){
        view->my_pen.setStyle(Qt::NoPen);
    } else {
        if(view->my_pen.style() == Qt::NoPen)
            view->my_pen.setStyle(Qt::SolidLine);
        view->my_pen.setBrush(brush);
    }
    // un contorno alla volta, come un riempimento alla volta: scegliere qualunque altro tipo di
    // bordo butta via il pennello, altrimenti i dab resterebbero sopra la nuova penna e la scelta
    // sembrerebbe non aver fatto nulla. Un contorno a pennello passa STYLE_BRUSH esplicito perché
    // la sua penna È una tinta unita e il brush da solo non potrebbe mai dirlo.
    if(!for_fill && kind != STYLE_BRUSH)
        view->my_stroke_brush.stamp = QImage();
    // una texture appena scelta arriva opaca (QBrush(tile) parte da un colore nero pieno): dalle
    // subito l'opacità che lo slider mostra già, altrimenti il cursore starebbe a metà e il
    // riempimento sarebbe pieno finché non lo si tocca
    // live=false: qui si sta ADOTTANDO un pennello, non modificando lo stick — a portarlo sullo
    // stick ci pensano i bottoni Apply (o il doppio click della libreria pattern)
    if(brush.style() == Qt::TexturePattern)
        SetPaintOpacity(for_fill, for_fill ? brush_opacity_slider->value()
                                           : pen_opacity_slider->value(), false);
    if(for_fill){
        // a new tile is the new original; the tinted one coming back (the Image options dialog
        // re-seeded from the current brush) is not, or a second tint would stack on the first
        if(brush.style() == Qt::TexturePattern && brush.textureImage().cacheKey() != texture_tinted_key){
            texture_source = brush.textureImage();
            if(colorize_check->isChecked())
                RetintTexture();
        }
        colorize_row->setVisible(brush.style() == Qt::TexturePattern);
    }
    (for_fill ? fill_kind : stroke_kind) = kind < 0 ? KindOfBrush(brush) : kind;
    SyncStyleCombo(for_fill);
    RefreshStyleSwatch(for_fill);
}

/// @details The kind is remembered rather than read back from the brush because a brush cannot tell
/// an image from a pattern, nor a brush border from a solid one (see StyleKind).
void Widget::SyncStyleCombo(bool for_fill)
{
    QComboBox *combo = for_fill ? fill_type_combo : stroke_type_combo;
    const int index = combo->findData(for_fill ? fill_kind : stroke_kind);
    if(index >= 0){
        QSignalBlocker mute(combo); // activated() is not emitted from code, currentIndexChanged is
        combo->setCurrentIndex(index);
    }
}

/// @details The swatch is the button (selectBrushColorBtn / chooseColorBtn): it is redrawn at
/// the button's current size, which widget.ui lets shrink from 50 to 25 px. The border swatch
/// has a transparent square hole, so it reads as an outline next to the solid fill square.
void Widget::RefreshStyleSwatch(bool for_fill)
{
    QPushButton *button = for_fill ? ui->selectBrushColorBtn : ui->chooseColorBtn;
    const QBrush brush = for_fill ? view->my_brush
                                  : (view->my_pen.style() == Qt::NoPen ? QBrush(Qt::NoBrush)
                                                                       : view->my_pen.brush());
    const int side = qMax(8, qMin(button->width(), button->height()) - 2);
    QPixmap swatch(side, side);
    swatch.fill(Qt::transparent);
    QPainter painter(&swatch);
    const QRectF outer(0.5, 0.5, side - 1, side - 1);
    const qreal hole = side * 0.25;   // border thickness: a quarter of the side
    const QRectF inner = outer.adjusted(hole, hole, -hole, -hole);
    painter.setPen(Qt::NoPen);
    if(brush.style() == Qt::NoBrush){
        // empty box with a diagonal: the usual sign for "no colour"
        painter.setPen(QPen(Qt::gray));
        painter.drawLine(outer.bottomLeft(), outer.topRight());
    } else {
        QPainterPath shape;
        shape.addRect(outer);
        if(!for_fill)
            shape.addRect(inner);   // OddEvenFill: the inner rect becomes the hole
        // a texture carries its opacity in the brush colour's alpha, which Qt ignores when it
        // paints one: apply it here like StickGraphicsItem::FillAndStroke() does
        painter.setOpacity(StickGraphicsItem::FillOpacity(brush));
        painter.fillPath(shape, brush);
        painter.setOpacity(1);
    }
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(Qt::gray));
    painter.drawRect(outer);
    if(!for_fill)
        painter.drawRect(inner);
    painter.end();
    button->setIcon(QIcon(swatch));
    button->setIconSize(swatch.size());
    if(for_fill && brush_color_btn != nullptr){ // the Brush tab's copy, not built yet at startup
        brush_color_btn->setIcon(button->icon());
        brush_type_combo->setCurrentIndex(fill_type_combo->currentIndex());
    }
}

/**
 * @details Re-opens the chooser for whatever the Border type combo currently says, rather
 * than always the colour picker: this is the button that used to BE the colour picker, so
 * it stays the one place to go back and edit the current stroke — the gradient's stops, the
 * pattern library, another image file — instead of the type having to be re-picked from the
 * combo to get its options back.
 */
void Widget::on_chooseColorBtn_clicked()
{
    ChooseStyle(false, stroke_type_combo->currentData().toInt());
}
/**
 * @details `SetGraphics(all, attribute)`'s first argument is the actual difference
 * between each of these button pairs below: false applies to just the current stick,
 * true applies to every stick in the current stickfigure.
 */
void Widget::on_setStickColorBtn_clicked()
{
    view->SetGraphics(false, ATTRIBUTE_PENCOLOR);
}

/// @details All-sticks counterpart of on_setStickColorBtn_clicked() — see its doc.
void Widget::on_setAllSticksColorBtn_clicked()
{
    view->SetGraphics(true,ATTRIBUTE_PENCOLOR);
}

/// @details Single-stick pen-width counterpart — see on_setStickColorBtn_clicked()'s doc.
void Widget::on_setPenThicknessBtn_clicked()
{
    view->SetGraphics(false, ATTRIBUTE_PENWIDTH);
}

/// @details All-sticks pen-width counterpart — see on_setStickColorBtn_clicked()'s doc.
void Widget::on_setPenThicknessAllBtn_clicked()
{
    view->SetGraphics(true, ATTRIBUTE_PENWIDTH);
}

/// @details Fill twin of on_chooseColorBtn_clicked() — see its doc: it re-opens the options
/// of the fill's CURRENT type, which for a solid fill is the colour picker as always.
void Widget::on_selectBrushColorBtn_clicked()
{
    ChooseStyle(true, fill_type_combo->currentData().toInt());
}

/// @details All-sticks brush-color counterpart — see on_setStickColorBtn_clicked()'s doc.
void Widget::on_setAllBrushColorBtn_clicked()
{
    view->SetGraphics(true, ATTRIBUTE_BRUSHCOLOR);
}

/// @details Single-stick brush-color counterpart — see on_setStickColorBtn_clicked()'s doc.
void Widget::on_setBrushColorBtn_clicked()
{
    view->SetGraphics(false, ATTRIBUTE_BRUSHCOLOR);
}

/// @details Switches to the manipulate tool (drag a stick's free end, dragging its children along).
void Widget::on_manipulateBtn_clicked()
{
    view->SetTool(MANIPULATE);
}



/**
 * @details Applies the slider's value as alpha on the current pen paint, mirroring it onto the
 * numeric spinbox. Handled by SetPaintOpacity() so the stroke and the fill cannot drift apart.
 */
void Widget::on_penOpacitySlider_valueChanged(int value)
{
    Q_UNUSED(value)
    SetPaintOpacity(false, pen_opacity_slider->value());
    pen_opacity_spinbox->setValue(pen_opacity_slider->value());
}

/// @details Fill counterpart of on_penOpacitySlider_valueChanged().
void Widget::on_fillOpacitySlider_valueChanged(int value)
{
    Q_UNUSED(value)
    SetPaintOpacity(true, brush_opacity_slider->value());
    brush_opacity_spinbox->setValue(brush_opacity_slider->value());
}

/**
 * @details One place for both sliders, and for the two brush kinds the alpha means something
 * different for:
 * - a **solid colour** — the alpha IS the colour's, which is what these sliders always wrote;
 * - a **texture** — the alpha of a texture brush's QBrush::color() is unused by Qt's rendering
 *   (setColor() is documented as having no effect on one), so it is free to carry the tile's
 *   opacity, which StickGraphicsItem::FillOpacity() reads back at paint time. Absolute, not
 *   compounding, and it persists with the brush: nothing new to serialize.
 *
 * The stroke goes through `setBrush()` rather than `setColor()`, because QPen::setColor()
 * REPLACES the pen's brush with a flat one — it would turn a textured stroke into a plain colour.
 *
 * It writes to the SELECTED STICK as well as to the current paint (@p live). The sliders used to
 * change only the current paint, so nothing happened until an Apply button was pressed — which,
 * next to the controls that do act at once (the type combos apply on Apply, but the anchoring and
 * tiling boxes are immediate), read as the opacity simply being ignored. Now they behave like
 * every other per-stick slider in the panel: one StoreUndo() at the start of a drag, coalesced by
 * a sliderFlags latch, so the whole drag is one undo step.
 *
 * - a **gradient** — its opacity is its stops', scaled relative to the most opaque one, so the
 *   transparency dialled per stop keeps its ratios and the slider still reads one number. That is
 *   also the only place it CAN live: QDataStream restores a QBrush's colour for a solid and a
 *   texture but not for a gradient (measured), so an alpha parked there would vanish on save.
 *
 * All three go through ReadPaintOpacity()/WritePaintOpacity() (stickdata.h), which is what keeps
 * this slider, its echo in Animation::UpdateStyleControls() and the paint path from disagreeing
 * about where a given kind of brush keeps the number.
 */
void Widget::SetPaintOpacity(bool for_fill, int percent, bool live)
{
    auto tinted = [percent](QBrush brush) {
        WritePaintOpacity(&brush, percent / 100.0);
        return brush;
    };
    auto fadeable = [](const QBrush &brush) {
        return brush.style() != Qt::NoBrush; // solo il vuoto non ha niente da sbiadire
    };
    // il pennello corrente: quel che erediteranno i prossimi stick e gli Apply
    if(fadeable(for_fill ? view->my_brush : view->my_pen.brush())){
        if(for_fill)
            view->my_brush = tinted(view->my_brush);
        else
            view->my_pen.setBrush(tinted(view->my_pen.brush()));
        RefreshStyleSwatch(for_fill);
    }
    if(!live || view->my_animation->current_frame == nullptr)
        return;
    // ...e lo stick selezionato, subito
    StickData *cs = view->my_animation->CurrentFrame()->CurrentStick();
    if(cs == nullptr)
        return;
    // a vector stick's current shape, otherwise the stick (StickData::Paint())
    const StickData::PaintRef paint = cs->Paint(view->my_animation->CurrentVectorShape(cs));
    if(for_fill ? !fadeable(*paint.brush)
                : (paint.pen->style() == Qt::NoPen || !fadeable(paint.pen->brush())))
        return;
    bool &latch = for_fill ? sliderFlags.fillOpacity : sliderFlags.penOpacity;
    if(!latch){
        view->StoreUndo(CMD_SIMPLE); // un solo passo di undo per tutto il trascinamento
        latch = true;
    }
    if(for_fill)
        *paint.brush = tinted(*paint.brush);
    else
        paint.pen->setBrush(tinted(paint.pen->brush()));
    if(cs->view)
        cs->view->Refresh(0);
    if(view->my_animation->CurrentFrame()->CurrentStickFigure())
        view->my_animation->CurrentFrame()->CurrentStickFigure()->UpdateIcon();
}

/// @details Lowers the drag latch so the NEXT drag starts a fresh undo entry — the same
/// coalescing pattern as on_imgWSlider_sliderReleased() and friends.
void Widget::on_penOpacitySlider_sliderReleased()
{
    sliderFlags.penOpacity = false;
}

/// @details Fill counterpart of on_penOpacitySlider_sliderReleased().
void Widget::on_fillOpacitySlider_sliderReleased()
{
    sliderFlags.fillOpacity = false;
}

/// @details Numeric-entry twin of the pen-opacity slider — mirrors onto it.
void Widget::on_penOpacitySpinbox_valueChanged(int arg1)
{
    pen_opacity_slider->setValue(pen_opacity_spinbox->value());
}

/// @details Numeric-entry twin of the brush-opacity slider — mirrors onto it.
void Widget::on_fillOpacitySpinbox_valueChanged(int arg1)
{
    brush_opacity_slider->setValue(brush_opacity_spinbox->value());
}


/// @details Switches to the whole-stickfigure rotate tool (drag to rotate every stick together around the figure's origin).
void Widget::on_rotateStickFigureBtn_clicked()
{
    view->SetTool(ROTATE);
}

/// @details Switches to the whole-stickfigure scale tool (drag to resize every stick together, proportionally).
void Widget::on_scaleStickFigureBtn_clicked()
{
    view->SetTool(SCALE);
}

/**
 * @details Numeric alternative to the interactive scale tool: snapshots each stick's
 * pre-scale length/pen-width as the reference (mirroring what the interactive drag does
 * on press), applies the percentage from the spinbox to every stick in the current
 * figure, then resets the spinbox back to 100 (the control is a one-shot multiplier,
 * not a persistent scale-factor display).
 */
void Widget::on_stickFigureScaleSpinbox_editingFinished()
{
    // la guardia sotto arrivava DOPO il primo ciclo, che dereferenziava già la figura corrente
    if(view->my_animation->CurrentFrame()->CurrentStickFigure() == nullptr)
        return;
    view->StoreUndo();
    for(StickData*s:view->my_animation->CurrentFrame()->CurrentStickFigure()->stick_list){
        if(s->view){
            s->view->scale_buffer = s->my_line.length();
            s->view->width_buffer = s->pen.width();
        }
    }
    if(view->my_animation->CurrentFrame()->CurrentStickFigure() != nullptr){
        for(StickData* s:view->my_animation->CurrentFrame()->CurrentStickFigure()->stick_list){
            if(s->view)
                s->view->Scale((float)stick_figure_scale_spinbox->value()/100);

        }

    }
    stick_figure_scale_spinbox->setValue(100);
}

/**
 * @details Numeric alternative to the interactive rotate tool: applies the spinbox's
 * degree value as an absolute rotation of every stick in the current figure around its
 * origin, then resets the spinbox to 0 (a one-shot rotation amount, not a persistent
 * angle display, mirroring on_stickFigureScaleSpinbox_editingFinished()'s pattern).
 */
void Widget::on_stickFigureRotationSpinbox_editingFinished()
{
    view->StoreUndo();
    if(view->my_animation->CurrentFrame()->CurrentStickFigure() != nullptr){
        for(StickData* s:view->my_animation->CurrentFrame()->CurrentStickFigure()->stick_list){
            if(s->view){
                s->view->angle_buffer2 = s->my_line.angle();
                s->view->Rotate(stick_figure_rotation_spinbox->value());
                s->view->angle_buffer2 = s->my_line.angle();
            }
        }

    }
    stick_figure_rotation_spinbox->setValue(0);
}

/// @details Switches to the whole-scene pan tool (drag to move every stickfigure in the frame together).
void Widget::on_moveSceneBtn_clicked()
{
    view->SetTool(MOVESCENE);
}

/// @details Switches to the whole-scene scale tool (drag to resize every stickfigure in the frame together).
void Widget::on_scaleSceneBtn_clicked()
{
    view->SetTool(SCALESCENE);
}

/// @details Switches to the whole-scene rotate tool (drag to rotate every stickfigure in the frame together).
void Widget::on_rotateSceneBtn_clicked()
{
    view->SetTool(ROTATESCENE);
}

/// @details Flips one figure with the historical per-stick rotation trick (the fixed
/// point is the figure's master origin); `horizontal` picks the mirror axis.
static void FlipOneFigure(StickFigure *figure, bool horizontal)
{
    for(StickData* s:figure->stick_list){
        if(s->view){
            s->view->angle_buffer2 = s->my_line.angle();
            s->view->Rotate(horizontal ? 2*(90-s->my_line.angle())
                                       : (-2*s->my_line.angle()));
        }
    }
}

/// @details Mirrors every stick in the current figure across its own horizontal axis by
/// rotating each 180° minus twice its current angle. With a multi-selection the flip
/// pivots on the transform handle: each figure flips in place, then its anchor is
/// mirrored across the handle's horizontal axis.
void Widget::on_verticalFlipBtn_clicked()
{
    if(view->MultiSelectionActive()){
        view->StoreUndo();
        QPointF center = view->multi_pivot; // il perno visibile della maniglia
        for(StickFigure *S : view->multi_selection){
            if(S->master_stick == nullptr || S->stick_list.isEmpty())
                continue;
            FlipOneFigure(S, false);
            S->Traslate(0, 2*(center.y() - S->master_stick->my_line.p1().y()));
        }
        view->UpdateMultiSelectionUI();
        return;
    }
    if(view->my_animation->CurrentFrame()->CurrentStickFigure() != nullptr){
        view->StoreUndo(); // mancava: il flip era l'unica mutazione senza snapshot
        FlipOneFigure(view->my_animation->CurrentFrame()->CurrentStickFigure(), false);
    }
}

/// @details Vertical-axis counterpart of on_verticalFlipBtn_clicked() — same rotation trick, mirrored the other way.
void Widget::on_HorizontalFlipBtn_clicked()
{
    if(view->MultiSelectionActive()){
        view->StoreUndo();
        QPointF center = view->multi_pivot; // il perno visibile della maniglia
        for(StickFigure *S : view->multi_selection){
            if(S->master_stick == nullptr || S->stick_list.isEmpty())
                continue;
            FlipOneFigure(S, true);
            S->Traslate(2*(center.x() - S->master_stick->my_line.p1().x()), 0);
        }
        view->UpdateMultiSelectionUI();
        return;
    }
    if(view->my_animation->CurrentFrame()->CurrentStickFigure() != nullptr){
        view->StoreUndo(); // mancava, come nel flip verticale
        FlipOneFigure(view->my_animation->CurrentFrame()->CurrentStickFigure(), true);
    }
}

/// @details Snapshots the current stickfigure into `view->copy_stick_figure_buffer` (replacing whatever was copied before) for on_pasteStickFigureBtn_clicked() to consume. With a multi-selection active, every selected figure is snapshotted into `view->multi_copy_buffer` instead.
void Widget::on_copyStickFigureBtn_clicked()
{
    view->ExitDrawMode(); // finalizza il disegno prima di estrarre la figura (snapshot pulito)
    // la copia più recente vince: copiare svuota SEMPRE l'altro buffer
    qDeleteAll(view->multi_copy_buffer);
    view->multi_copy_buffer.clear();
    if(view->MultiSelectionActive()){
        for(StickFigure *S : view->multi_selection){
            if(!S->stick_list.isEmpty())
                view->multi_copy_buffer.append(ExtractStickFigureData(*S));
        }
        return;
    }
    if(view->my_animation->CurrentFrame()->CurrentStickFigure() != nullptr){
        // il buffer è puro dato (Phase 2b): liberarlo e riestrarlo è tutto qui,
        // niente copyFlag e niente pulizia manuale degli stick
        delete view->copy_stick_figure_buffer;
        view->copy_stick_figure_buffer = ExtractStickFigureData(*view->my_animation->CurrentFrame()->CurrentStickFigure());
    }
}

/// @details Adds a new layer populated from the copy buffer (PopulateLiveStickFigure()); refuses with an error dialog if nothing has been copied yet this session. A multi-selection copy pastes one new layer per copied figure and selects the pasted set.
void Widget::on_pasteStickFigureBtn_clicked()
{
   view->ExitDrawMode(); // il paste aggiunge/riempie layer: chiudi prima la sessione di disegno
   if(!view->multi_copy_buffer.isEmpty()){
       view->StoreUndo(CMD_SIMPLE);
       QList<StickFigure*> pasted;
       for(StickFigureData *data : view->multi_copy_buffer){
           StickFigure* added = AddStick();
           PopulateLiveStickFigure(added,*data,true,true);
           added->Refresh(0);
           for(StickData*s:added->stick_list){
               view->my_animation->CurrentFrame()->total_sticks.append(s);
           }
           view->AddHandles(added);
           pasted.append(added);
       }
       view->SetMultiSelectionList(pasted); // le figure incollate diventano la selezione
       return;
   }
   if(view->copy_stick_figure_buffer != nullptr){
       view->StoreUndo(CMD_SIMPLE);
       StickFigure* added =AddStick();
       PopulateLiveStickFigure(added,*view->copy_stick_figure_buffer,true,true);
       added->Refresh(0);
       for(StickData*s:added->stick_list){
           view->my_animation->CurrentFrame()->total_sticks.append(s);

       }
       view->AddHandles(added);
   }
   else{
       QMessageBox::about(this,"error","no stickfigure was copied in memory");
   }

}

/**
 * @details Validates a stickfigure is selected and non-empty, then arms the JOIN tool —
 * the actual merge happens in MyView::mousePressEvent()'s JOIN case once the user picks
 * the second stickfigure to join into this one.
 */
void Widget::on_joinBtn_clicked()
{
    if(view->my_animation->CurrentFrame()->CurrentStickFigure()== nullptr){
        QMessageBox::about(this,"Error","First you must select a stickfigure");
        return;

    }else{
        if(view->my_animation->CurrentFrame()->CurrentStickFigure()->stick_list.count()==0){
            QMessageBox::about(this,"Error","current stickfigure is empty cannot join an empty stickfigure");
            return;
        }else{
            // conditions are met, set the tool
            view->SetTool(JOIN);
            QMessageBox::about(this,"Info","select which stickfigure must be joined with the current one");
        }
    }

}

/**
 * @brief Widget::on_splitBtn_clicked callback to action that
 * divides a single stickfigure item into two by severing the joint selected and its children
 */
void Widget::on_splitBtn_clicked()
{

    view->SplitStickFigure();
}

/**
 * @details Welds the current stick back together with the stick(s) it was previously
 * Chop()-ped from (StickFigure::Weld()), and removes the welded-away sticks from the
 * frame's z-order list since they no longer exist as separate entries.
 */
void Widget::on_joinStick_clicked()
{
    if(view->my_animation->CurrentFrame()->CurrentStickFigure() == nullptr || view->my_animation->CurrentFrame()->CurrentStick() == nullptr)
        return;
    view->StoreUndo();
    QList<StickData*> toWeld = view->my_animation->CurrentFrame()->CurrentStickFigure()->Weld(view->my_animation->CurrentFrame()->CurrentStick());
    for(StickData*s:toWeld){
        view->my_animation->CurrentFrame()->total_sticks.removeAll(s);
    }
    //view->my_animation->CurrentFrame()->CleanTotalSticks();
}

/**
 * @details Splits the current stick into two at its midpoint (StickFigure::Chop()),
 * refreshing handles around the operation since the figure's stick count changes.
 */
void Widget::on_splitStick_clicked()
{
    if(view->my_animation->CurrentFrame()->CurrentStickFigure() == nullptr || view->my_animation->CurrentFrame()->CurrentStick() == nullptr)
    {
        return;
    }
    view->StoreUndo();
    view->RemoveHandles(view->my_animation->CurrentFrame()->CurrentStickFigure());
    StickData* added = view->my_animation->CurrentFrame()->CurrentStickFigure()->Chop(view->my_animation->CurrentFrame()->CurrentStick());
    view->AddHandles(view->my_animation->CurrentFrame()->CurrentStickFigure());
    view->my_animation->CurrentFrame()->total_sticks.append(added);
}

/// @details Switches to the freeze tool (MyView's FREEZE): every stick clicked becomes frozen.
void Widget::on_freezeStickBtn_clicked()
{
    view->SetTool(FREEZE);
}

/// @details Switches to the unfreeze tool (MyView's UNFREEZE): every stick clicked is unfrozen.
void Widget::on_unfreezeStickBtn_clicked()
{
    view->SetTool(UNFREEZE);
}



/// @details Re-roots the current stickfigure's tree at the current stick (StickFigure::SetMaster()).
void Widget::on_setMasterNodeBtn_clicked()
{
    if(view->my_animation->CurrentFrame()->CurrentStickFigure() == nullptr ||
            view->my_animation->CurrentFrame()->CurrentStickFigure()->stick_list.isEmpty()||
            view->my_animation->CurrentFrame()->CurrentStick() == nullptr)
        return;
    view->StoreUndo();
    view->my_animation->CurrentFrame()->CurrentStickFigure()->SetMaster(view->my_animation->CurrentFrame()->CurrentStick());
}

/**
 * @details Saves the currently-open library first (so its in-progress edits aren't
 * lost), then creates a brand new, empty *.samlib file at the chosen path and switches
 * to it as the open library.
 */
void Widget::on_createNewLibraryBtn_clicked()
{
    on_saveCurrentLibraryBtn_clicked();
    QString file_name = QFileDialog::getSaveFileName(this,tr("create a new SAM library"),
                       lib_folder.path(),"SAM Library(*.samlib)");
    if(file_name.length()>0){
        view->ClearCurrentLib();
        view->SaveLibrary(file_name);
        my_library_list_widget->clear();
        DetectLibraries();
    }
    if(QFile::exists(file_name)){
        view->LoadLibrary(file_name);
        // il file può essere stato salvato FUORI dalla cartella librerie: DetectLibraries()
        // non lo elenca, e [0] su una lista vuota leggeva fuori dai limiti
        QList<QListWidgetItem*> found = my_library_list_widget->findItems(QFileInfo(file_name).fileName(),Qt::MatchExactly);
        if(!found.isEmpty()){
            my_library_list_widget->setCurrentRow(my_library_list_widget->row(found[0]));
        }
    }

}

/**
 * @details Sets every stick in the current figure to the same Z depth, then re-sorts
 * `total_sticks` by Z so push-to-top/bottom and move-stick-up/down (which walk that
 * list to find the next-nearest neighbor) see the new order immediately rather than
 * the stale pre-change one.
 */
void Widget::on_setAllDepthBtn_clicked()
{
    if(view->my_animation->CurrentFrame()->CurrentStickFigure() != nullptr
            && !view->my_animation->CurrentFrame()->CurrentStickFigure()->stick_list.isEmpty()){
        view->StoreUndo(CMD_SIMPLE);
        float val = depth_spinbox->value();
        for(StickData* s:view->my_animation->CurrentFrame()->CurrentStickFigure()->stick_list){
            s->z = val;
            if(s->view)
                s->view->setZValue(val); // mancava: senza setZValue() il riordino non si vedeva a schermo
        }
        view->my_animation->CurrentFrame()->CurrentStickFigure()->base_z = val;
        // riordina total_sticks in base alla nuova Z: usato da push-to-top/bottom e move-stick-up/down
        // per trovare il vicino corretto, altrimenti restava nell'ordine (ormai sbagliato) precedente
        std::sort(view->my_animation->CurrentFrame()->total_sticks.begin(),view->my_animation->CurrentFrame()->total_sticks.end(),
                  [](StickData* a, StickData* b){ return a->z < b->z; });
        view->my_animation->CurrentFrame()->Refresh();
    }
}

/// @details Single-stick counterpart of on_setAllDepthBtn_clicked() — see its doc for the total_sticks re-sort.
void Widget::on_setDepthBtn_clicked()
{
    if(view->my_animation->CurrentFrame()->CurrentStickFigure() != nullptr
            && !view->my_animation->CurrentFrame()->CurrentStickFigure()->stick_list.isEmpty()
            && view->my_animation->CurrentFrame()->CurrentStick()){
        view->StoreUndo(CMD_SIMPLE);
        float val = depth_spinbox->value();
        view->my_animation->CurrentFrame()->CurrentStick()->z = val;
        if(view->my_animation->CurrentFrame()->CurrentStick()->view)
            view->my_animation->CurrentFrame()->CurrentStick()->view->setZValue(val); // mancava: senza setZValue() il riordino non si vedeva a schermo
        // riordina total_sticks in base alla nuova Z, per lo stesso motivo di on_setAllDepthBtn_clicked
        std::sort(view->my_animation->CurrentFrame()->total_sticks.begin(),view->my_animation->CurrentFrame()->total_sticks.end(),
                  [](StickData* a, StickData* b){ return a->z < b->z; });
        view->my_animation->CurrentFrame()->Refresh();
    }
}

/// @details Mirrors the typed depth value onto the slider (scaled ×100, since the slider is integer-stepped and depth is a float).
void Widget::on_depthSpinbox_valueChanged(double arg1)
{
    depth_slider->setValue(arg1*100);
}

/// @details Mirrors the slider back onto the spinbox (÷100 — see on_depthSpinbox_valueChanged()).
void Widget::on_depthSlider_valueChanged(int value)
{
    float val = (float)value;
    depth_spinbox->setValue(val/100);
}

/// @details Switches to the rectangle-drawing tool.
void Widget::on_drawRectBtn_clicked()
{
        view->SetTool(DRAWRECT);
}

/// @details Debug/dev toggle: swaps the second tools-tab between the image-editing panel and the advanced-stick panel.
void Widget::on_pushButton_clicked()
{
    static bool yo = false;
    yo = !yo;
    if(yo){
    ui->toolsTabWidget->removeTab(1);
    ui->toolsTabWidget->insertTab(1,advanced_img_tab,"rectangle");
    }
    else{
        ui->toolsTabWidget->removeTab(1);
        ui->toolsTabWidget->insertTab(1,ui->advancedTab,"advanced");
    }
}

/// @details Switches to the taper-drawing tool.
void Widget::on_drawTaperBtn_clicked()
{
    view->SetTool(DRAWTAPER);
}

/// @details Switches to the freehand tool: two clicks place an invisible FREEHAND stick,
/// then MyView drops into draw mode (see DrawCmd()/EnterDrawMode()).
void Widget::on_drawFreehandBtn_clicked()
{
    view->SetTool(DRAWFREEHAND);
}

/// @details Switches to the trapezoid-drawing tool.
void Widget::on_drawTrapezoidBtn_clicked()
{
    view->SetTool(DRAWTRAPEZOID);
}

/// @details Translates every stick in the current figure so its master stick's origin lands at the canvas center.
void Widget::on_moveStickFigureToCenterBtn_clicked()
{
    if(view->my_animation->CurrentFrame()->CurrentStickFigure() == nullptr)
        return;
    if(view->my_animation->CurrentFrame()->CurrentStickFigure()->stick_list.isEmpty())
        return;
    int dx = -view->my_animation->CurrentFrame()->CurrentStickFigure()->master_stick->my_line.p1().x()+W/2;
    int dy = -view->my_animation->CurrentFrame()->CurrentStickFigure()->master_stick->my_line.p1().y()+H/2;
    view->my_animation->CurrentFrame()->CurrentStickFigure()->Traslate(dx,dy);
}

/**
 * @details The live preview writes straight into the figure, so before StoreUndo() the old
 * options are put back: the undo snapshot must hold the pre-change state (CLAUDE.md "Command
 * flow and undo"). StoreUndo() is called only when something actually changed.
 */
void Widget::ShowLayerOptions(StickFigure *figure)
{
    Frame *frame = view->my_animation->CurrentFrame();
    if(figure == nullptr || frame == nullptr || !frame->stick_figures.contains(figure))
        return;
    const LayerOptions before = figure->layer_options;
    LayerOptionsDialog dialog(this);
    dialog.Seed(before);
    connect(&dialog, &LayerOptionsDialog::Changed, this, [&dialog, figure, frame]{
        figure->layer_options = dialog.Options();
        frame->SyncLayerEffects();
    });
    const bool accepted = dialog.exec() == QDialog::Accepted;
    const LayerOptions after = dialog.Options();
    figure->layer_options = before;
    if(accepted && after != before){
        view->StoreUndo();
        figure->layer_options = after;
    }
    frame->SyncLayerEffects();
}

/**
 * @details Moves the current stick to the end of `total_sticks` (frontmost draw order)
 * and raises its Z to just above the current maximum across every stick in the frame
 * (clamped to MAXDEPTH), so it's guaranteed to render in front of everything else, not
 * just reordered without a matching Z change.
 */
void Widget::on_pushToTopBtn_clicked()
{
    if(view->my_animation->CurrentFrame()->CurrentStickFigure() == nullptr)
        return;
    if(view->my_animation->CurrentFrame()->CurrentStickFigure()->stick_list.isEmpty() || view->my_animation->CurrentFrame()->CurrentStick()== nullptr)
        return;
    view->StoreUndo();
    view->my_animation->CurrentFrame()->total_sticks.move(view->my_animation->CurrentFrame()->total_sticks.indexOf(view->my_animation->CurrentFrame()->CurrentStick()),view->my_animation->CurrentFrame()->total_sticks.length()-1);

    float MaxZ = view->my_animation->CurrentFrame()->CurrentStick()->z;
    for(StickFigure* S:view->my_animation->CurrentFrame()->stick_figures){
        for(StickData*s:S->stick_list){
            if(s->z>MaxZ){
                MaxZ = s->z;
            }
        }
    }
    if(MaxZ>MAXDEPTH)
        MaxZ = MAXDEPTH;

    view->my_animation->CurrentFrame()->CurrentStick()->z = MaxZ;
    if(view->my_animation->CurrentFrame()->CurrentStick()->view)
        view->my_animation->CurrentFrame()->CurrentStick()->view->setZValue(view->my_animation->CurrentFrame()->CurrentStick()->z);

    view->my_animation->CurrentFrame()->Refresh();

}

/// @details Bottom-of-stack counterpart of on_pushToTopBtn_clicked() — moves to index 0 and lowers Z to just below the current minimum (clamped to MINDEPTH).
void Widget::on_pushToButtonBtn_clicked()
{
    if(view->my_animation->CurrentFrame()->CurrentStickFigure() == nullptr)
        return;
    if(view->my_animation->CurrentFrame()->CurrentStickFigure()->stick_list.isEmpty() || view->my_animation->CurrentFrame()->CurrentStick()== nullptr)
        return;
    view->StoreUndo();
    view->my_animation->CurrentFrame()->total_sticks.move(view->my_animation->CurrentFrame()->total_sticks.indexOf(view->my_animation->CurrentFrame()->CurrentStick()),0);

    float MinZ = view->my_animation->CurrentFrame()->CurrentStick()->z;
    for(StickFigure* S:view->my_animation->CurrentFrame()->stick_figures){
        for(StickData*s:S->stick_list){
            if(s->z<MinZ){
                MinZ = s->z;
            }
        }
    }
    if(MinZ<MINDEPTH)
        MinZ = MINDEPTH;

    view->my_animation->CurrentFrame()->CurrentStick()->z = MinZ;
    if(view->my_animation->CurrentFrame()->CurrentStick()->view)
        view->my_animation->CurrentFrame()->CurrentStick()->view->setZValue(view->my_animation->CurrentFrame()->CurrentStick()->z);

    view->my_animation->CurrentFrame()->Refresh();
}



/// @details Numeric alternative to the interactive elongate tool: resizes the current stick's line to the typed length, keeping its start point and angle fixed (StickFigure::Elongate()).
void Widget::on_elongateSpinbox_editingFinished()
{
    if(view->my_animation->CurrentFrame()->CurrentStickFigure()!= nullptr && view->my_animation->CurrentFrame()->CurrentStick() !=nullptr){
        QLineF lineBuf = view->my_animation->CurrentFrame()->CurrentStick()->my_line;
        lineBuf.setLength(elongate_spinbox->value());
        QPointF coord= lineBuf.p2();

        view->my_animation->CurrentFrame()->CurrentStickFigure()->Elongate(coord,view->my_animation->CurrentFrame()->CurrentStick());
    }

}

/// @details Moves the entire current stickfigure layer to the very front of the frame's draw order.
void Widget::on_pushStickFigureToTop_clicked()
{
    view->StoreUndo();
    view->MoveStickFigureZ(0,MODE_TOP);
}

/// @details Moves the entire current stickfigure layer to the very back of the frame's draw order.
void Widget::on_pushStickFigureToBottom_clicked()
{
    view->StoreUndo();
    view->MoveStickFigureZ(0,MODE_BOTTOM);
}

/**
 * @details Moves the current stick one step forward in draw order: first looks for
 * another stick at the exact same Z already ahead of it in `total_sticks` (a plain
 * reorder, no Z change); failing that, finds the next-higher Z across the whole frame
 * and adopts it (a Z change, since there was no tie to slot in next to).
 */
void Widget::on_moveStickUp_clicked()
{
    if(view->my_animation->CurrentFrame()->CurrentStickFigure() == nullptr)
        return;
    if(view->my_animation->CurrentFrame()->CurrentStickFigure()->stick_list.isEmpty() || view->my_animation->CurrentFrame()->CurrentStick()== nullptr)
        return;
    view->StoreUndo();
    int oldIdx = view->my_animation->CurrentFrame()->total_sticks.indexOf(view->my_animation->CurrentFrame()->CurrentStick());
    int newIdx = view->my_animation->CurrentFrame()->total_sticks.indexOf(view->my_animation->CurrentFrame()->CurrentStick())+1;
    if(newIdx >= view->my_animation->CurrentFrame()->total_sticks.length())
        return;
    StickData* minorBuffer = nullptr;
    //1 scansiona la lista cerca se ci sta uno sopra con Z uguale
    for(StickData*s:view->my_animation->CurrentFrame()->total_sticks){
        if(s!=view->my_animation->CurrentFrame()->CurrentStick() && (s->z==view->my_animation->CurrentFrame()->CurrentStick()->z && view->my_animation->CurrentFrame()->total_sticks.indexOf(s)>oldIdx))
        {
            if(minorBuffer == nullptr){
                minorBuffer = s;
            }
            else if(view->my_animation->CurrentFrame()->total_sticks.indexOf(s)<view->my_animation->CurrentFrame()->total_sticks.indexOf(minorBuffer)){
                minorBuffer = s;
            }
        }
    }
    if(minorBuffer != nullptr){
        view->my_animation->CurrentFrame()->total_sticks.move(oldIdx,view->my_animation->CurrentFrame()->total_sticks.indexOf(minorBuffer));
        view->my_animation->CurrentFrame()->Refresh(0);
        return;
    }
    for(StickData*s:view->my_animation->CurrentFrame()->total_sticks){
        if(s!=view->my_animation->CurrentFrame()->CurrentStick() && (s->z>view->my_animation->CurrentFrame()->CurrentStick()->z ))
        {
            if(minorBuffer == nullptr){
                minorBuffer = s;
            }
            else if(s->z <= minorBuffer->z){
                if(s->z == minorBuffer->z && view->my_animation->CurrentFrame()->total_sticks.indexOf(s)<view->my_animation->CurrentFrame()->total_sticks.indexOf(minorBuffer)){
                    minorBuffer = s;
                }
                else if(s->z<minorBuffer->z){
                    minorBuffer = s;
                }
            }
        }
    }
    if(minorBuffer !=nullptr){

        view->my_animation->CurrentFrame()->CurrentStick()->z = minorBuffer->z;
        if(oldIdx<view->my_animation->CurrentFrame()->total_sticks.indexOf(minorBuffer))
            view->my_animation->CurrentFrame()->total_sticks.move(oldIdx,view->my_animation->CurrentFrame()->total_sticks.indexOf(minorBuffer));
        view->my_animation->CurrentFrame()->Refresh(0);
        return;

    }
}

/// @details Mirror image of on_moveStickUp_clicked() — looks backward instead of forward for a same-Z tie, then the next-lower Z across the frame.
void Widget::on_moveStickDown_clicked()
{
    if(view->my_animation->CurrentFrame()->CurrentStickFigure() == nullptr)
        return;
    if(view->my_animation->CurrentFrame()->CurrentStickFigure()->stick_list.isEmpty() || view->my_animation->CurrentFrame()->CurrentStick()== nullptr)
        return;
    view->StoreUndo();
    int oldIdx = view->my_animation->CurrentFrame()->total_sticks.indexOf(view->my_animation->CurrentFrame()->CurrentStick());
    int newIdx = view->my_animation->CurrentFrame()->total_sticks.indexOf(view->my_animation->CurrentFrame()->CurrentStick())-1;
    if(newIdx < 0)
        return;
    StickData* minorBuffer = nullptr;
    //1 scansiona la lista cerca se ci sta uno sotto con Z uguale
    for(StickData*s:view->my_animation->CurrentFrame()->total_sticks){
        if(s!=view->my_animation->CurrentFrame()->CurrentStick() && (s->z==view->my_animation->CurrentFrame()->CurrentStick()->z && view->my_animation->CurrentFrame()->total_sticks.indexOf(s)<oldIdx))
        {
            if(minorBuffer == nullptr){
                minorBuffer = s;
            }
            else if(view->my_animation->CurrentFrame()->total_sticks.indexOf(s)>view->my_animation->CurrentFrame()->total_sticks.indexOf(minorBuffer)){
                minorBuffer = s;
            }
        }
    }
    if(minorBuffer != nullptr){
        view->my_animation->CurrentFrame()->total_sticks.move(oldIdx,view->my_animation->CurrentFrame()->total_sticks.indexOf(minorBuffer));
        view->my_animation->CurrentFrame()->Refresh(0);
        return;
    }
    for(StickData*s:view->my_animation->CurrentFrame()->total_sticks){
        if(s!=view->my_animation->CurrentFrame()->CurrentStick() && (s->z<view->my_animation->CurrentFrame()->CurrentStick()->z ))
        {
            if(minorBuffer == nullptr){
                minorBuffer = s;
            }
            else if(s->z >= minorBuffer->z){
                if(s->z == minorBuffer->z && view->my_animation->CurrentFrame()->total_sticks.indexOf(s)>view->my_animation->CurrentFrame()->total_sticks.indexOf(minorBuffer)){
                    minorBuffer = s;
                }
                else if(s->z>minorBuffer->z){
                    minorBuffer = s;
                }
            }
        }
    }
    if(minorBuffer !=nullptr){

        view->my_animation->CurrentFrame()->CurrentStick()->z = minorBuffer->z;
        if(oldIdx>view->my_animation->CurrentFrame()->total_sticks.indexOf(minorBuffer))
            view->my_animation->CurrentFrame()->total_sticks.move(oldIdx,view->my_animation->CurrentFrame()->total_sticks.indexOf(minorBuffer));
        view->my_animation->CurrentFrame()->Refresh(0);
        return;

    }
}

/**
 * @details Confirms before deleting the *.samlib file itself; the list row is removed
 * either way (via the `removeLibraryGoto` label) whether the on-disk file existed and
 * was actually deleted or had already gone missing out from under the app.
 */
void Widget::on_deleteLibrary_clicked()
{
    QString file_name = "";
    int idx = my_library_list_widget->currentRow();
    if(idx>=0 && idx<my_library_list_widget->count()){
        QVariant buffer;
        buffer = my_library_list_widget->item(idx)->data(Qt::UserRole);
        file_name = qvariant_cast<QString>(buffer);
        if(QFile::exists(file_name)){
            // check if user wants to delete a file
            int ret  = QMessageBox::warning(this, tr("delete File"),
                                            tr("This will delete the file associated to the library .\n"
                                               "Do you want to proceed?"),
                                            QMessageBox::Yes | QMessageBox::No
                                            );
            if(ret == QMessageBox::Yes){
                QFile file (file_name);
                file.remove();
                file.close();
                goto removeLibraryGoto;
            }

        }else{
            removeLibraryGoto:

            my_library_list_widget->clearSelection();
            QListWidgetItem *item = my_library_list_widget->takeItem(idx);
            delete  item;
            if(my_library_list_widget->count()>0){
                my_library_list_widget->setCurrentRow(0);
            }else{
                my_current_library_widget->clear();
            }

        }
    }
}
/**
 * @details Snapshots every SELECTED frame into `frame_copy_buffer` for
 * on_pasteFrame_clicked() to consume — one frame with no multi-selection, the whole block
 * with one. The buffer is pure data (Phase 2b): direct extraction, no stream and no flags,
 * and cheap in memory whatever the block's size, since a snapshot shares its images with
 * the live sticks (QImage is copy-on-write — see CLAUDE.md "Images are shared").
 */
void Widget::on_cpyFrame_clicked()
{
    qDeleteAll(frame_copy_buffer);
    frame_copy_buffer.clear();
    for(Frame *frame : SelectedFrames())
        frame_copy_buffer.append(ExtractFrameData(*frame));
}

/**
 * @details Two different pastes, told apart by how many frames were copied:
 * - a BLOCK of frames enters as frames, in its original order, right after the current one
 *   (MyView::InsertFrames(), one undo step for the lot). The buffer is handed Clone()s, so
 *   the same block can be pasted again;
 * - a single frame keeps its historical behaviour and merges instead: one new layer per
 *   stickfigure in the buffer is added to the *current* frame rather than creating a frame
 *   for it, and the last figure pasted becomes the new current selection. It is the only way
 *   to fold one frame's figures into another, so it is deliberately not unified with the above.
 */
void Widget::on_pasteFrame_clicked()
{
    if(frame_copy_buffer.isEmpty())
        return;
    view->ExitDrawMode(); // il paste aggiunge layer al frame corrente: chiudi prima il disegno
    if(frame_copy_buffer.count() > 1){
        QList<FrameData *> snapshots;
        for(FrameData *copied : frame_copy_buffer)
            snapshots.append(copied->Clone()); // l'undo stack li prende in proprietà, il buffer resta
        view->InsertFrames(view->my_animation->CurrentFrame()->frame_number + 1, snapshots);
        return;
    }
    view->StoreUndo();
    // add a new stickfigure per every stickfigure in the copy buffer
    for(StickFigureData*S:frame_copy_buffer.first()->stick_figures){
        StickFigure *added = AddStick();
        PopulateLiveStickFigure(added,*S,true,true);
        for(StickData*s:added->stick_list){
            view->my_animation->CurrentFrame()->total_sticks.append(s);
        }
        view->AddHandles(added); // mancava: senza questo i manici degli stick incollati non comparivano
        added->linked_item->setData(Qt::DisplayRole,added->name);
        added->UpdateIcon(); // mancava: l'icona del layer incollato restava quella vuota di AddStick()
        if(frame_copy_buffer.first()->stick_figures.last() == S){
            view->my_animation->UpdateSelection(added);
            my_stick_figure_widget_list->setCurrentRow(my_stick_figure_widget_list->row(added->linked_item));
        }
    }
    // move to new frame
    view->my_animation->CurrentFrame()->Refresh();
    // UpdateFrameOrder (sotto) NON aggiorna nessuna icona nonostante il commento originale:
    // aggiorna solo StickGraphicsItem::order/num_of_items. L'anteprima del frame va aggiornata esplicitamente qui.
    view->my_animation->CurrentFrame()->UpdateIcon();

    // update list icons
    view->UpdateFrameOrder(view->my_animation->CurrentFrame());
}


/// @details Mirrors the slider back onto the numeric spinbox (see on_thicknessSpinBox_valueChanged() for the reverse direction).
void Widget::on_lineThicknessSlider_sliderMoved(int position)
{
    ui->thicknessSpinBox->setValue(position);
}

/// @details Switches to the clamp tool.
void Widget::on_clampToolBtn_clicked()
{
    view->SetTool(CLAMP);
}

/// @details Switches to the displace tool (MyView's DISPLACE): select a stick, then move/turn its
/// drawn shape through its Stick Transform.
void Widget::on_displaceToolBtn_clicked()
{
    view->SetTool(DISPLACE);
}
/// @details "Copy sticks": MyView::CopyStickBranch(), whose refusal is shown as a warning.
void Widget::on_copyStickBtn_clicked()
{
    QString refusal = view->CopyStickBranch();
    if(!refusal.isEmpty())
        QMessageBox::warning(this, tr("Copy sticks"), refusal);
}
/// @details "Paste sticks": MyView::PasteStickBranch(), whose refusal is shown as a warning.
void Widget::on_pasteStickBtn_clicked()
{
    QString refusal = view->PasteStickBranch(false);
    if(!refusal.isEmpty())
        QMessageBox::warning(this, tr("Paste sticks"), refusal);
}
/// @details "Paste sticks at origin": MyView::PasteStickBranch(true), whose refusal is shown as a warning.
void Widget::on_pasteStickAtOriginBtn_clicked()
{
    QString refusal = view->PasteStickBranch(true);
    if(!refusal.isEmpty())
        QMessageBox::warning(this, tr("Paste sticks at origin"), refusal);
}
///@brief switches to the polygon drawing tool
void Widget::on_addPolyBtn_clicked()
{
    view->SetTool(DRAWPOLY);
}

///@brief switches to the multi-line drawing tool
void Widget::on_multiLineBtn_clicked()
{
    view->SetTool(DRAWMULTI);
}

///@brief adds or deletes ik chains
void Widget::on_addIkBtn_clicked()
{
    view->SetTool(DRAW_IK);
}

///@brief switches to the text stick tool
void Widget::on_drawTextBtn_clicked()
{
    view->SetTool(DRAWTEXT);
}

void Widget::on_drawVectorBtn_clicked()
{
    view->SetTool(DRAWVECTOR);
}

/// @details A layer row's thumbnail: the shape alone, fitted into the icon, filled and outlined
/// with its own brush and pen. ponytail: plain QPainter calls, so a brush border shows as the pen
/// and a texture keeps its scene-scale placement; the canvas and the figure icon are exact.
static QIcon VectorShapeIcon(const VectorShape &shape, const QTransform &to_scene)
{
    QPixmap pm(32, 32);
    pm.fill(Qt::transparent);
    const QPainterPath path = VectorPath(shape, to_scene);
    const QRectF box = path.controlPointRect();
    const qreal extent = qMax(box.width(), box.height());
    if(extent > 1e-6){
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing);
        const qreal k = 26.0 / extent;
        p.translate(16, 16);
        p.scale(k, k);
        p.translate(-box.center());
        QPen pen(shape.pen);
        if(pen.widthF() * k < 1.0){
            pen.setCosmetic(true); // a pen thinner than a pixel at this scale would vanish
            pen.setWidthF(1.0);
        }
        p.setPen(pen);
        p.setBrush(shape.brush);
        p.drawPath(path);
    }
    return QIcon(pm);
}


/// @details The VECTOR panel: the vector tools, the shape layers and their buttons. The rows
/// list the top shape first, as a layer panel does, so row r is shape count-1-r. Every action is a
/// MyView method (reachable from the tests, which do not link this file); the panel only maps rows
/// to shape indices and is echoed back through refresh_vector_panel.
void Widget::BuildVectorPanel()
{
    advanced_vector_tab = new QWidget();
    QVBoxLayout *col = new QVBoxLayout(advanced_vector_tab);

    // 36x36 PNGs in the palette next to the Draw Tools group; the hover/pressed/checked look comes from
    // ToolButtonStyle()
    ToolPalette *palette = new ToolPalette("vectorToolPalette");
    mode_tools->addWidget(palette); // page 1, after the freehand palette: SyncModeTools() relies on it
    QButtonGroup *tools = new QButtonGroup(advanced_vector_tab);
    tools->setExclusive(false); // "no tool" is a state too: clicking the active tool turns it off
    struct { const char *tip; int id; QIcon icon; const char *name; } entries[] = {
        { QT_TR_NOOP("Pen: draw shapes. Click = sharp corner, click and drag = curve, click the first "
                     "point = close, right click = end an open shape. {cancel}, {finish} or a double click = done.\n"
                     "Starting on the end point of an open shape continues that shape; starting on the "
                     "outline of the selected shape adds a point there."),
          MyView::VT_PEN, QIcon(":/resources/36_pen_00001.png"), "vectorPenBtn" },
        { QT_TR_NOOP("Rectangle: drag a box to add a rectangle shape with the current fill and border (Style column)."),
          MyView::VT_RECT, QIcon(":/resources/36_rect_00001.png"), "vectorRectBtn" },
        { QT_TR_NOOP("Ellipse: drag a box to add an ellipse shape with the current fill and border (Style column)."),
          MyView::VT_ELLIPSE, QIcon(":/resources/36_ellipse_00001.png"), "vectorEllipseBtn" },
        { QT_TR_NOOP("Lasso: drag around points to select them ({addToSelection} adds). {delete} removes them."),
          MyView::VT_LASSO, QIcon(":/resources/36_select_00001.png"), "vectorLassoBtn" }, // the lasso drawing (files' names are swapped)
        { QT_TR_NOOP("Rectangle select: drag a box around points to select them ({addToSelection} adds). {delete} removes them."),
          MyView::VT_RECT_SELECT, QIcon(":/resources/36_rectangle_selection_00001.png"), "vectorRectSelectBtn" }, // the freehand panel's Select icon
        { QT_TR_NOOP("Fill bucket: click a shape to give it the current fill (Style column)."),
          MyView::VT_FILL, QIcon(":/resources/36_fill_00001.png"), "vectorFillBtn" },
        { QT_TR_NOOP("Border bucket: click a shape to give it the current border, width included (Style column)."),
          MyView::VT_STROKE, QIcon(":/resources/36_border_00001.png"), "vectorStrokeBtn" },
        { QT_TR_NOOP("Fill and border bucket: click a shape to give it both the current fill and the "
                     "current border, width included (Style column)."),
          MyView::VT_FILL_STROKE, QIcon(":/resources/36_fillandstroke_00001.png"), "vectorFillStrokeBtn" },
        { QT_TR_NOOP("Transform: click a shape to select it ({addToSelection} adds or removes one), click a point to "
                     "select it, drag on empty canvas to lasso points. Drag the selection to move it; the "
                     "box's squares scale it ({snap} on a corner keeps the proportions) and the knob turns "
                     "it ({snap} = 15 degree steps)."),
          MyView::VT_TRANSFORM, QIcon(":/resources/36_transform_00001.png"), "vectorTransformBtn" } }; // the four-arrow move drawing
    for(const auto &entry : entries){
        QToolButton *b = NewToolButton(palette, entry.icon, tr(entry.tip));
        b->setObjectName(entry.name);
        tools->addButton(b, entry.id);
        palette->AddTool(b);
    }
    connect(tools, &QButtonGroup::idClicked, this, [this, tools](int id){
        ShowToolOptions(view->my_animation, advanced_vector_tab, StickData::VECTOR);
        view->SetVectorTool(tools->button(id)->isChecked() ? id : int(MyView::VT_NONE));
    });
    // the buttons follow the tool however it changes (Esc, a tool switch, a selection change)
    connect(view, &MyView::VectorToolChanged, this, [tools](int active){
        for(QAbstractButton *b : tools->buttons()){
            QSignalBlocker mute(b);
            b->setChecked(tools->id(b) == active);
        }
    });
    QLabel *hint = new QLabel(tr("{editPoints}+drag moves points and curve handles; {breakCurve}+drag on a handle "
                                 "makes a sharp corner."), advanced_vector_tab);
    hint->setWordWrap(true);
    col->addWidget(hint);
    QPushButton *curve_btn = new QPushButton(tr("Sharp / Curved"), advanced_vector_tab);
    curve_btn->setObjectName("vectorCurveBtn");
    curve_btn->setToolTip(tr("Turn the selected points into curves, or back into sharp corners"));
    col->addWidget(curve_btn);
    connect(curve_btn, &QPushButton::clicked, this, [this]{
        view->ToggleVectorNodeCurves();
    });

    // the shape layers: the section is shared with the freehand draw panel (BuildLayerSection())
    LayerPanelOps<VectorShape> ops;
    ops.noun = tr("shape");
    ops.name = "vector";
    ops.stick = [this]{ return view->VectorStick(); };
    ops.layers = [](StickData *cs){
        return cs->stick_type == StickData::VECTOR ? &cs->vector_shapes : nullptr;
    };
    ops.depth = [](const StickData *cs, int i){ return cs->VectorShapeDepth(i); };
    ops.icon = [](const StickData *cs, int i){ return VectorShapeIcon(cs->vector_shapes[i], cs->PolygonTransform()); };
    ops.current = [this](StickData *cs){ return view->my_animation->CurrentVectorShape(cs); };
    ops.set_current = [this](int i){
        view->my_animation->vector_shape_row = i;
        view->my_animation->UpdateStyleControls(); // the Style column follows the shape
    };
    ops.set_visible = [this](int i, bool visible){ view->SetVectorShapeVisible(i, visible); };
    ops.rename = [this](int i, const QString &name){ view->RenameVectorShape(i, name); };
    ops.move = [this](int i, int delta){ view->MoveVectorShape(i, delta); };
    ops.remove = [this](QList<int> indices){ view->DeleteVectorShapes(indices); };
    ops.copy = [this](QList<int> indices){ view->CopyVectorShapes(indices); };
    ops.paste = [this]{ return view->PasteVectorShapes(); };
    ops.flip = [this](QList<int> indices, bool horizontal){ view->FlipVectorShapes(indices, horizontal); };
    ops.set_mask = [this](int i, int mask, bool inverted){ view->SetVectorShapeMask(i, mask, inverted); };
    ops.set_depth_enabled = [this](bool on){ view->SetVectorDepthEnabled(on); };
    ops.set_depth = [this](QList<int> indices, double depth){ view->SetVectorShapeDepth(indices, depth); };
    ops.reset_depths = [this]{ view->ResetVectorShapeDepths(); };
    refresh_vector_panel = BuildLayerSection(advanced_vector_tab, col, ops, &vector_panel_sync);

    // queued: the edits that announce themselves can run from inside one of the list's own
    // signals (a rename, a visibility toggle), and rebuilding the rows there would delete the
    // very item being reported
    auto refresh_current = [this]{
        StickData *cs = view->VectorStick();
        if(cs != nullptr && refresh_vector_panel)
            refresh_vector_panel(cs);
    };
    connect(view, &MyView::VectorShapesChanged, this, refresh_current, Qt::QueuedConnection);
    connect(view, &MyView::UndoIndexChanged, this, refresh_current, Qt::QueuedConnection);

    // the magnet and the smudge, created last (AddToolWithOptions()), after the nine tools.
    // The tool buttons' two connections above cover them too
    QWidget *magnet_row = AddToolWithOptions(advanced_vector_tab, palette, tools, col, "vectorMagnet",
        ":/resources/36_magnet_00001.png",
        tr("Magnet: drag near the current shape to move its points around the press, "
           "less the farther they are"), MyView::VT_MAGNET);
    AddOptionSpin(magnet_row, "vectorMagnetStrength", tr("Intensity"), 0, 100, &view->vector_magnet_strength,
                  tr("How much of the drag the point under the press follows"), tr("%"));
    AddOptionSpin(magnet_row, "vectorMagnetRadius", tr("Radius"), 5, 500, &view->vector_magnet_radius,
                  tr("How far from the press the magnet reaches, in screen pixels"), tr(" px"));
    QWidget *smudge_row = AddToolWithOptions(advanced_vector_tab, palette, tools, col, "vectorSmudge",
        ":/resources/36_smudge_00001.png",
        tr("Smudge: drag across the current shape to push its points along with the brush "
           "(the freehand brush's size, hardness and opacity)"), MyView::VT_SMUDGE);
    // the freehand brush's own state, so the two panels share one brush
    QSpinBox *smudge_size = AddOptionSpin(smudge_row, "vectorSmudgeSize", tr("Size"), 1, 500, &view->draw_brush_size,
                                          tr("Brush diameter in screen pixels (the freehand brush's size)"), tr(" px"));
    QSpinBox *smudge_opacity = AddOptionSpin(smudge_row, "vectorSmudgeOpacity", tr("Opacity"), 0, 100,
                                             &view->draw_brush_opacity,
                                             tr("How far the points follow the brush (100% = all the way)"), tr("%"));
    // a row shows only while its tool is the vector tool: every way out of it (Esc, Enter, its own
    // button, another toolbar tool, a frame change, leaving draw mode) goes through SetVectorTool().
    // The brush may have changed in the Brush tab meanwhile, so the smudge's values are re-read
    connect(view, &MyView::VectorToolChanged, this, [this, magnet_row, smudge_row, smudge_size, smudge_opacity](int active){
        magnet_row->setVisible(active == MyView::VT_MAGNET);
        smudge_row->setVisible(active == MyView::VT_SMUDGE);
        QSignalBlocker mute_size(smudge_size), mute_opacity(smudge_opacity);
        smudge_size->setValue(view->draw_brush_size);
        smudge_opacity->setValue(view->draw_brush_opacity);
    });
}
