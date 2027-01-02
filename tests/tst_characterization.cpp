// Characterization tests (REFACTOR_PLAN.md, Phase 0).
// They assert the CURRENT behavior of the model/undo/serialization code, driving it exactly the
// way the UI handlers in widget.cpp / myview.cpp do — each helper cites the call site it
// replicates. If a later refactor phase changes observable behavior, a failure here means
// "behavior changed", not necessarily "behavior is wrong".
#include <QtTest>
#include <cmath>
#include <QFontDatabase>
#include <QGraphicsScene>
#include <QGraphicsRectItem>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QtEndian>
#include <QTemporaryFile>
#include <QRegularExpression>
#include "myview.h"
#include "gradientdialog.h"
#include "patternlibrary.h"
#include "uiItems.h"
#include "framepresenter.h"
#include "stkformat.h"
#include "abrbrush.h"
#include "brushpicker.h"
#include "mfvideo.h"
#include "avimjpeg.h"
#include "imageexport.h"
#include "updatecheck.h"
#include "kritabundle.h"
#include "contentseed.h"
#include "controlserver.h"
#include "toolpalette.h"
#include "theme.h"
#include "shortcuts.h"
#include <QInputDialog>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPushButton>
#include <QAction>
#include <QKeySequenceEdit>
#include <QShortcut>
#include <QScrollBar>
#include <QComboBox>
#include <QListWidget>
extern int handle_size; // tests/test_globals.cpp
#include <QtCore/private/qzipwriter_p.h>
#if __has_include(<QtZlib/zlib.h>) // gzip for the synthetic .nodemc clips, as stkformat.cpp
#include <QtZlib/zlib.h>
#else
#include <zlib.h>
#endif
#ifdef Q_OS_WIN
// the memory benchmarks' process counter, declared by hand: windows.h macros (LoadLibrary, near/far) clash with this file
extern "C" {
struct BenchPMC { unsigned long cb; unsigned long PageFaultCount; size_t Peak1, Work, Q1, Q2, Q3, Q4, Pagefile, PeakPagefile, PrivateUsage; };
__declspec(dllimport) int __stdcall K32GetProcessMemoryInfo(void *process, BenchPMC *counters, unsigned long size);
}
#endif

extern QGraphicsScene *scene;
extern QGraphicsRectItem *my_rect;
extern QGraphicsRectItem *limit_rect;
extern MyView *V;
extern bool is_pressed; // myview.cpp: a left/press gesture in progress
extern qint32 W;
extern qint32 H;
extern FrameData *stick_library_buffer;

// QMessageBox's static helpers are modal and would hang a headless run: close whatever modal
// box appears, and count them so a test can also require that the user WAS told.
struct ModalDismisser
{
    QTimer timer;
    int dismissed = 0;
    ModalDismisser()
    {
        timer.setInterval(10);
        QObject::connect(&timer, &QTimer::timeout, [this]{
            if(QWidget *modal = QApplication::activeModalWidget()){
                dismissed++;
                modal->close();
            }
        });
        timer.start();
    }
};

// The slots share one animation and expect its last frame to be current: a test that opens other
// animations puts the original back on screen and frees the others from a destructor, so a
// failing QVERIFY (an early return) cannot leave a later slot on the wrong animation.
struct DocumentRestore
{
    MyView *view;
    AnimationDocument *home;
    ~DocumentRestore()
    {
        view->ActivateDocument(home);
        const QList<AnimationDocument *> documents = view->documents;
        for (AnimationDocument *doc : documents)
            if (doc != home)
                view->DestroyDocument(doc);
    }
};

class TestCharacterization : public QObject
{
    Q_OBJECT

    MyView *view = nullptr;

    Frame *CurrentFrame() { return view->my_animation->current_frame; }
    StickFigure *CurrentStickFigure() { return CurrentFrame()->current_stick_figure; }

    // replicates Widget::AddStick() (widget.cpp:421)
    StickFigure *AddStick(const QString &name = QString())
    {
        return CurrentFrame()->AddStickFigure(my_stick_figure_widget_list, name);
    }

    // replicates Widget::AddFrame() (widget.cpp:487)
    Frame *AddFrame()
    {
        view->StoreUndo(CMD_ADDFRAME);
        int pos = 0;
        if (view->my_animation->frame_list.count() >= 1)
            pos = CurrentFrame()->frame_number + 1;
        Frame *added_frame = view->SetUpFrame(pos);
        view->MoveToFrame(added_frame);
        AddStick();
        return added_frame;
    }

    // replicates MyMainWindow::on_actionNew_Blank_Animation_triggered() (mymainwindow.cpp): a new
    // animation in its own tab, active, with one starter frame and no unsaved work
    AnimationDocument *OpenDocument()
    {
        AnimationDocument *doc = view->NewDocument();
        view->ActivateDocument(doc);
        AddFrame();
        CurrentFrame()->current_stick_figure = CurrentFrame()->stick_figures[0];
        doc->op_count = 0;
        return doc;
    }

    // replicates MyView::DrawCmd() for a LINE stick, press + release (myview.cpp:449) —
    // DrawCmd itself is private and only reachable through mouse events
    StickData *DrawStick(QPointF from, QPointF to)
    {
        StickFigure *figure = CurrentStickFigure();
        view->StoreUndo();
        figure->StartDrawing(&from, view->my_pen, view->my_brush);
        StickData *drawn = figure->current_stick;
        FramePresenter::AttachView(drawn, scene);
        drawn->view->selected = true;
        drawn->hard_top = hard_top_check->isChecked();
        drawn->hard_bottom = hard_bottom_check->isChecked();
        drawn->pen = view->my_pen;
        figure->EndDrawing(&to);
        scene->addItem(drawn->view->stick_handle[0]);
        scene->addItem(drawn->view->stick_handle[1]);
        CurrentFrame()->UpdateIcon();
        view->my_animation->UpdateTab(drawn->stick_type);
        CurrentFrame()->total_sticks.append(drawn);
        view->my_animation->UpdateSelection(drawn);
        return drawn;
    }

    // A closed or open square shape in a VECTOR stick's normalized local frame: corner anchors,
    // no handles. @p brush fills it, no pen outlines it unless one is set afterwards.
    static VectorShape SquareShape(QPointF origin, qreal size, const QBrush &brush, bool closed = true)
    {
        VectorShape shape;
        shape.closed = closed;
        shape.brush = brush;
        shape.pen = QPen(Qt::NoPen);
        for (const QPointF &corner : { QPointF(0, 0), QPointF(size, 0), QPointF(size, size), QPointF(0, size) }) {
            VectorNode node;
            node.pos = origin + corner;
            shape.nodes << node;
        }
        return shape;
    }

    // DrawStick() turned into a finished VECTOR stick holding @p shapes, selected, as
    // ConvertStick() leaves a converted stick (img_angle tracking the spine)
    StickData *AddVectorStick(QPointF from, QPointF to, const QList<VectorShape> &shapes)
    {
        StickData *stick = DrawStick(from, to);
        stick->stick_type = StickData::VECTOR;
        stick->img_angle = -atan2(stick->my_line.dx(), stick->my_line.dy()) * 180 / M_PI;
        stick->vector_shapes = shapes;
        stick->view->Refresh(0);
        view->my_animation->UpdateSelection(stick);
        // it was selected as a LINE: make its top shape current, as selecting a vector stick does
        view->my_animation->vector_shape_row = shapes.count() - 1;
        return stick;
    }

    // Group D bug 2: changing the master stick reverses the spine (p1<->p2) of the sticks
    // on the parent chain. A POLYGON/MULTILINE in that chain must keep its shape in scene
    // space (its vertices are stored normalized to the reversed spine's frame; before the
    // fix they flipped/reshaped). Builds master(LINE)->middle(vertex)->grandchild(LINE),
    // makes the grandchild master (SetDirectChainAsMaster -> reverses master+middle) and
    // checks the middle stick's scene vertices are unchanged. (Not a test slot: the
    // ChangeMasterKeeps*Shape wrappers drive it.) @p transformed gives the middle stick a
    // Stick Transform, so its drawn endpoints are no longer its spine's.
    void ChangeMasterKeepsVertexShape(qint32 middle_type, bool transformed = false)
    {
        AddFrame();
        StickFigure *fig = CurrentStickFigure();
        // wipe whatever AddStick/DrawStick may have left; build a clean linear chain
        qDeleteAll(fig->stick_list);
        fig->stick_list.clear();

        StickData *master = new StickData();
        master->stick_type = StickData::LINE;
        master->my_line = QLineF(100, 100, 100, 200);
        master->parent = nullptr;
        master->stepchild = false;

        StickData *mid = new StickData();
        mid->stick_type = middle_type;
        mid->my_line = QLineF(100, 200, 200, 200);
        mid->parent = master;
        mid->stepchild = false;
        if (transformed) {
            mid->local_xf.offset = QPointF(15, -25);
            mid->local_xf.angle = 35;
            mid->local_xf.scale = QPointF(0.8, 1.4);
            mid->local_xf.flip_v = true;
            mid->global_xf.angle = -20;
            mid->global_xf.flip_h = true;
        }
        // choose scene vertices, then store them normalized to mid's current frame
        QList<QPointF> want;
        if (middle_type == StickData::MULTILINE)
            want << QPointF(130, 180) << QPointF(170, 220); // interior only (endpoints are p1/p2)
        else
            want << QPointF(120, 180) << QPointF(180, 180) << QPointF(150, 240);
        QTransform inv = mid->PolygonTransform().inverted();
        if (middle_type == StickData::VECTOR) {
            // the same points as one closed shape's anchors, each with two bezier handles
            VectorShape shape;
            shape.closed = true;
            for (const QPointF &p : want) {
                VectorNode node;
                node.pos = inv.map(p);
                node.in_handle = inv.map(p - QPointF(10, 5)) - node.pos;
                node.out_handle = inv.map(p + QPointF(12, -4)) - node.pos;
                shape.nodes << node;
            }
            mid->vector_shapes << shape;
        }
        else for (const QPointF &p : want)
            mid->polygon_points.append(inv.map(p));
        if (middle_type == StickData::MULTILINE) {
            mid->vertex_widths << 3 << 4 << 5 << 6;        // per-vertex incl. endpoints
            mid->vertex_curvatures << 0.1f << 0.2f << 0.3f << 0.4f;
            // con un ramo: P1->(130,180)->P2 è la linea principale, (170,220) pende da P1.
            // Lo scambio p1<->p2 rovescia gli indici: i LATI devono restare gli stessi
            mid->vertex_parents = {-1, 0, 0, 1};
        }

        StickData *gc = new StickData();
        gc->stick_type = StickData::LINE;
        gc->my_line = QLineF(200, 200, 200, 300);
        gc->parent = mid;
        gc->stepchild = false;

        master->children << mid << gc; // children is flattened (all descendants)
        mid->children << gc;

        fig->stick_list << master << mid << gc;
        fig->master_stick = master;
        fig->current_stick = master;

        // scene positions of the middle stick's full vertex path, BEFORE the master change
        auto scene_verts = [&](StickData *s) {
            QList<QPointF> v;
            QTransform t = s->PolygonTransform();
            if (s->stick_type == StickData::VECTOR) { // anchors and handle tips
                for (const VectorNode &n : s->vector_shapes[0].nodes)
                    v << t.map(n.pos) << t.map(n.pos + n.in_handle) << t.map(n.pos + n.out_handle);
                return v;
            }
            if (s->stick_type == StickData::MULTILINE) v << s->DrawnLine().p1();
            for (const QPointF &p : s->polygon_points) v << t.map(p);
            if (s->stick_type == StickData::MULTILINE) v << s->DrawnLine().p2();
            return v;
        };
        QList<QPointF> before = scene_verts(mid);
        // a multiline's edges as unordered pairs of scene points (rounded, to compare them)
        auto scene_edges = [&](StickData *s) {
            QList<QPointF> v = scene_verts(s);
            QList<qint32> parents = s->MultilineParents();
            QSet<QString> edges;
            auto key = [](QPointF p) { return QString("%1,%2").arg(qRound(p.x())).arg(qRound(p.y())); };
            for (int i = 1; i < v.count(); i++) {
                QString a = key(v[i]), b = key(v[parents[i]]);
                edges.insert(a < b ? a + "|" + b : b + "|" + a);
            }
            return edges;
        };
        // (edges only exist for a multiline: its parents list is what pairs the vertices up)
        QSet<QString> edges_before = middle_type == StickData::MULTILINE ? scene_edges(mid) : QSet<QString>();

        fig->SetMaster(gc);
        QCOMPARE(fig->master_stick, gc); // the change actually happened

        if (middle_type == StickData::MULTILINE)
            QCOMPARE(scene_edges(mid), edges_before); // the branch still hangs from the same vertex
        QList<QPointF> after = scene_verts(mid);
        // the shape occupies the same scene points (order may reverse for a multiline —
        // same visual polyline), so compare as an unordered set within tolerance
        QCOMPARE(after.count(), before.count());
        for (const QPointF &b : before) {
            bool found = false;
            for (const QPointF &a : after)
                if (QLineF(a, b).length() < 0.5) { found = true; break; }
            QVERIFY2(found, "a vertex moved: shape flipped/reshaped on master change");
        }

        // ...and img_angle must keep tracking the (reversed) spine, exactly as a fresh
        // draw/Manipulate leaves it. StickGraphicsItem::Rotate() rewrites img_angle from
        // the drag direction on the first rotate; if the master change left it 180° off
        // (static render still fine, because polygon_points were baked against it) the
        // vertices snap on that first rotate (Group D follow-up).
        float expected = -atan2(mid->my_line.dx(), mid->my_line.dy()) * 180.0 / M_PI;
        float diff = std::fmod(std::abs(mid->img_angle - expected), 360.0f);
        if (diff > 180.0f) diff = 360.0f - diff;
        QVERIFY2(diff < 0.5f, "img_angle no longer tracks the spine: vertices jump on the first rotate");
    }

private slots:
    void initTestCase()
    {
        // mirrors the parts of Widget::Widget() (widget.cpp:143) the model layer depends on,
        // without the file I/O, the config dialogs and the library autoload
        my_stick_figure_widget_list = new QListWidget;
        my_frame_widget_list = new QListWidget;
        my_library_list_widget = new QListWidget;
        my_current_library_widget = new QListWidget;
        onion_skin_sb = new QSpinBox;   // value 0 -> UpdateOnionSkins() is a no-op
        fps_spin_box = new QSpinBox;
        img_rotation_slider = new QSlider;
        img_h_offset_slider = new QSlider;
        img_v_offset_slider = new QSlider;
        img_width_slider = new QSlider;
        img_height_slider = new QSlider;
        img_h_offset_spinbox = new QSpinBox;
        img_v_offset_spinbox = new QSpinBox;
        img_width_spinbox = new QSpinBox;
        img_height_spinbox = new QSpinBox;
        img_rotation_spinbox = new QSpinBox;
        pen_opacity_spinbox = new QSpinBox;
        brush_opacity_spinbox = new QSpinBox;
        line_edit_thickness_width_spinbox = new QSpinBox;
        stick_figure_scale_spinbox = new QSpinBox;
        stick_figure_rotation_spinbox = new QSpinBox;
        circle_squash_spinbox = new QSpinBox;
        elongate_spinbox = new QDoubleSpinBox;
        elongate_spinbox->setRange(0, W);
        depth_spinbox = new QDoubleSpinBox;
        pen_opacity_slider = new QSlider;
        brush_opacity_slider = new QSlider;
        depth_slider = new QSlider;
        taper_w_slider = new QSlider;
        taper_h_slider = new QSlider;
        advanced_rect_slider = new QSlider;
        edit_line_thickness_slider = new QSlider;
        edit_line_thickness_slider->setRange(0, 100);
        circle_squash_slider = new QSlider;
        circle_squash_slider->setRange(-100, 100);
        hard_top_check = new QCheckBox;
        hard_bottom_check = new QCheckBox;
        dbg_lbl = new QLabel;

        scene = new QGraphicsScene;
        view = new MyView;
        V = view;
        view->setScene(scene);
        view->my_animation->scene = scene;

        advanced_img_tab = new QWidget;
        advanced_transform_tab = new QWidget;
        advanced_vertex_tab = new QWidget;
        vertex_width_row = new QWidget(advanced_vertex_tab);
        vertex_width_slider = new QSlider;
        vertex_curve_slider = new QSlider;
        advanced_line_tab = new AdvancedLineWidget;
        advanced_circle_tab = new AdvancedCircleWidget;
        advanced_taper_tab = new AdvancedTaperWidget;
        advanced_rect_tab = new AdvancedTab;
        my_tab_widget = new QTabWidget;
        my_tab_widget->addTab(new QWidget, "tools");
        my_tab_widget->addTab(new QWidget, "placeholder"); // UpdateTab() swaps index 1

        my_rect = new QGraphicsRectItem(0, 0, W, H);
        my_rect->setZValue(-100);
        my_rect->setPen(Qt::NoPen);
        scene->addItem(my_rect);
        limit_rect = new QGraphicsRectItem(-W / 10.0, -H / 10.0, W * 1.1, H * 1.1);
        scene->setSceneRect(limit_rect->rect());

        AddFrame();
        CurrentFrame()->current_stick_figure = CurrentFrame()->stick_figures[0];
    }

    void StickLineRoundTrip()
    {
        StickData source;
        source.my_line = QLineF(1, 2, 3, 4);
        source.z = 5.5;
        source.stick_type = StickData::LINE;
        source.stepchild = true;
        source.parent_idx = 7;
        source.order = 3;
        source.pen = QPen(Qt::red);
        source.pen.setWidth(9);
        source.brush = QBrush(Qt::blue);

        QByteArray bytes;
        {
            QDataStream out(&bytes, QIODevice::WriteOnly);
            out << source;
        }
        StickData loaded;
        {
            QDataStream in(&bytes, QIODevice::ReadOnly);
            in >> loaded;
        }
        QCOMPARE(loaded.my_line, source.my_line);
        QCOMPARE(loaded.z, source.z);
        QCOMPARE(loaded.version, source.version);
        QCOMPARE(loaded.stick_type, source.stick_type);
        QCOMPARE(loaded.stepchild, source.stepchild);
        QCOMPARE(loaded.parent_idx, source.parent_idx);
        QCOMPARE(loaded.order, source.order);
        QCOMPARE(loaded.pen, source.pen);
        QCOMPARE(loaded.brush, source.brush);
    }

    void StickCircleRoundTrip()
    {
        StickData source;
        source.my_line = QLineF(10, 20, 30, 40);
        source.z = 1;
        source.stick_type = StickData::CIRCLE;
        source.img_angle = 33.5f;
        source.img_angle_offset = 42; // regression: used to reset on every save/load/clone
        source.img_h_scale = 1.5f;
        source.img_w_scale = 0.5f;
        source.img_offset = QPointF(3, 4);
        source.hard_top = true;
        source.hard_bottom = true;

        QByteArray bytes;
        {
            QDataStream out(&bytes, QIODevice::WriteOnly);
            out << source;
        }
        StickData loaded;
        {
            QDataStream in(&bytes, QIODevice::ReadOnly);
            in >> loaded;
        }
        QCOMPARE(loaded.stick_type, source.stick_type);
        QCOMPARE(loaded.img_angle, source.img_angle);
        QCOMPARE(loaded.img_angle_offset, source.img_angle_offset);
        QCOMPARE(loaded.img_h_scale, source.img_h_scale);
        QCOMPARE(loaded.img_w_scale, source.img_w_scale);
        QCOMPARE(loaded.img_offset, source.img_offset);
        QCOMPARE(loaded.hard_top, source.hard_top);
        QCOMPARE(loaded.hard_bottom, source.hard_bottom);
    }

    // regression (found during Phase 1a): the stick_img index must be written as a 4-byte
    // int — Qt6's QList::indexOf returns qsizetype, and streaming it uncast wrote 8 bytes
    // while operator>> reads 4, desyncing every IMAGE-stick save
    void StickImageRoundTrip()
    {
        StickData source;
        source.stick_type = StickData::IMAGE;
        source.my_line = QLineF(0, 0, 0, 50);
        source.z = 2;
        QImage *first_image = new QImage(8, 8, QImage::Format_ARGB32);
        first_image->fill(Qt::red);
        QImage *second_image = new QImage(8, 8, QImage::Format_ARGB32);
        second_image->fill(Qt::blue);
        source.stick_img_list << first_image << second_image;
        source.img_name_list << "red" << "blue";
        source.stick_img = second_image;
        source.img_angle_offset = 15;

        QByteArray bytes;
        {
            QDataStream out(&bytes, QIODevice::WriteOnly);
            out << source;
        }
        StickData loaded;
        {
            QDataStream in(&bytes, QIODevice::ReadOnly);
            in >> loaded;
        }
        QCOMPARE(loaded.stick_img_list.count(), 2);
        QCOMPARE(loaded.img_name_list, source.img_name_list);
        QCOMPARE(loaded.stick_img, loaded.stick_img_list[1]); // displayed-image index survives
        QCOMPARE(*loaded.stick_img_list[0], *first_image);
        QCOMPARE(*loaded.stick_img_list[1], *second_image);
        QCOMPARE(loaded.img_angle_offset, source.img_angle_offset);
        // no manual cleanup: ~StickData frees the images, ~stick only the handles
    }

    // FREEHAND is an IMAGE-like raster stick (its painted picture lives in stick_img like
    // an IMAGE's); the IsImageType() gates in the stream operators must serialize it the
    // same way. Guards the freehand-draw-mode feature's persistence: a saved drawing must
    // reload byte-identical.
    void StickFreehandRoundTrip()
    {
        StickData source;
        source.stick_type = StickData::FREEHAND;
        source.my_line = QLineF(20, 20, 20, 60);
        source.z = 3;
        QImage *drawing = new QImage(12, 9, QImage::Format_ARGB32);
        drawing->fill(Qt::transparent);
        drawing->setPixelColor(4, 3, QColor(10, 200, 30, 255)); // un pixel dipinto
        source.stick_img_list << drawing;
        source.img_name_list << "freehand";
        source.stick_img = drawing;
        source.img_angle = 0;
        source.img_offset = QPointF(0, 0);

        QByteArray bytes;
        {
            QDataStream out(&bytes, QIODevice::WriteOnly);
            out << source;
        }
        StickData loaded;
        {
            QDataStream in(&bytes, QIODevice::ReadOnly);
            in >> loaded;
        }
        QCOMPARE(loaded.stick_type, (qint32)StickData::FREEHAND);
        QVERIFY(loaded.IsImageType());
        QCOMPARE(loaded.stick_img_list.count(), 1);
        QVERIFY(loaded.stick_img != nullptr);
        QCOMPARE(*loaded.stick_img, *drawing);           // il disegno sopravvive intatto
        QCOMPARE(loaded.stick_img->pixelColor(4, 3), QColor(10, 200, 30, 255));
    }

    // TEXT stick: content/font/justification/spacing/wrap must survive a save-load (and a
    // Clone(), which copy/paste and undo go through), and a font this system doesn't have
    // must come back as Arial with the missing family reported in missing_text_fonts —
    // the only branch in the text feature that isn't plain field copying.
    void StickTextRoundTripAndFontFallback()
    {
        // svuota SUBITO: un residuo farebbe scattare il prompt (modale!) dentro il primo
        // MyView::LoadLibrary() dei test successivi
        missing_text_fonts.clear();
        // una famiglia davvero installata: in un ambiente headless il font DB è ridotto,
        // quindi la si chiede al sistema invece di codificarne una
        const QStringList installed = QFontDatabase::families();
        const QString real_family = installed.isEmpty() ? QString("Arial") : installed.first();

        StickData source;
        source.stick_type = StickData::TEXT;
        source.my_line = QLineF(100, 100, 300, 100);
        source.text = "first line\nsecond line";
        source.text_font = QFont(real_family, 21);
        // grassetto/corsivo/spaziatura lettere/stretch orizzontale viaggiano DENTRO il
        // QFont (il motivo per cui il campo è un QFont e non una stringa + un corpo)
        source.text_font.setBold(true);
        source.text_font.setItalic(true);
        source.text_font.setUnderline(true);
        source.text_font.setStrikeOut(true);
        source.text_font.setLetterSpacing(QFont::PercentageSpacing, 130);
        source.text_font.setStretch(150);
        source.text_align = Qt::AlignJustify;
        source.text_line_spacing = 1.75f;
        source.text_v_stretch = 175;           // stretch verticale: campo a sé (QFont non l'ha)
        source.text_word_wrap = false;
        source.img_offset = QPointF(-8, 12);   // posizionamento: campi dell'immagine riusati
        source.img_angle_offset = 30;

        QByteArray bytes;
        {
            QDataStream out(&bytes, QIODevice::WriteOnly);
            out << source;
        }
        StickData loaded;
        {
            QDataStream in(&bytes, QIODevice::ReadOnly);
            in >> loaded;
        }
        QCOMPARE(loaded.stick_type, (qint32)StickData::TEXT);
        QCOMPARE(loaded.text, source.text);
        QCOMPARE(loaded.text_font.family(), source.text_font.family());
        QCOMPARE(loaded.text_font.pointSize(), 21);
        QVERIFY(loaded.text_font.bold());
        QVERIFY(loaded.text_font.italic());
        QVERIFY(loaded.text_font.underline());
        QVERIFY(loaded.text_font.strikeOut());
        QCOMPARE(loaded.text_font.letterSpacingType(), QFont::PercentageSpacing);
        QCOMPARE(loaded.text_font.letterSpacing(), 130.0);
        QCOMPARE(loaded.text_font.stretch(), 150);
        QCOMPARE(loaded.text_align, source.text_align);
        QCOMPARE(loaded.text_line_spacing, source.text_line_spacing);
        QCOMPARE(loaded.text_v_stretch, source.text_v_stretch);
        QCOMPARE(loaded.text_word_wrap, false);
        QCOMPARE(loaded.img_offset, source.img_offset);
        QCOMPARE(loaded.img_angle_offset, source.img_angle_offset);

        StickData *clone = source.Clone();
        QCOMPARE(clone->text, source.text);
        QCOMPARE(clone->text_font, source.text_font);
        QCOMPARE(clone->text_align, source.text_align);
        QCOMPARE(clone->text_line_spacing, source.text_line_spacing);
        QCOMPARE(clone->text_v_stretch, source.text_v_stretch);
        QCOMPARE(clone->text_word_wrap, source.text_word_wrap);
        delete clone;

        // un record salvato prima che lo stretch verticale esistesse (version 2) resta
        // leggibile: il campo non è nel flusso e conserva il suo default
        StickData old_record;
        old_record.CopyFrom(source);
        old_record.version = 2;
        QByteArray old_bytes;
        {
            QDataStream out(&old_bytes, QIODevice::WriteOnly);
            out << old_record;
        }
        StickData old_loaded;
        {
            QDataStream in(&old_bytes, QIODevice::ReadOnly);
            in >> old_loaded;
        }
        // letto, il record sale al formato corrente: un nuovo salvataggio scrive ogni campo
        // (rimasto alla 2, avrebbe di nuovo saltato quelli nati dopo)
        QCOMPARE(old_loaded.version, StickData::CURRENT_VERSION);
        QCOMPARE(old_loaded.text, source.text);
        QCOMPARE(old_loaded.text_v_stretch, qint32(100)); // default, non letto dal file

        // font inesistente: fallback ad Arial + segnalazione per il prompt (solo se il font
        // DB è utilizzabile: senza font installati la sostituzione è disattivata per scelta)
        QVERIFY(missing_text_fonts.isEmpty()); // la famiglia reale non ha segnalato nulla
        if(installed.isEmpty())
            return;
        StickData missing;
        missing.stick_type = StickData::TEXT;
        missing.text = "x";
        missing.text_font = QFont("NoSuchFontFamily_1234", 14);
        QByteArray missing_bytes;
        {
            QDataStream out(&missing_bytes, QIODevice::WriteOnly);
            out << missing;
        }
        StickData substituted;
        {
            QDataStream in(&missing_bytes, QIODevice::ReadOnly);
            in >> substituted;
        }
        QCOMPARE(substituted.text_font.family(), QString("Arial"));
        QCOMPARE(substituted.text_font.pointSize(), 14); // il corpo NON viene toccato
        QVERIFY(missing_text_fonts.contains("NoSuchFontFamily_1234"));
        missing_text_fonts.clear();
    }

    // The TEXT paint path (stick.cpp): the paragraph is laid out along the stick and lands
    // on the side the local frame points to, the bounding rect grows to cover it, and an
    // EMPTY text stick paints its bare skeleton instead — the rule the 2-click drawing
    // preview relies on. Rendered offscreen the way Frame::UpdateIcon() does.
    void TextStickRendersTextAndPreviewSkeleton()
    {
        if(QFontDatabase::families().isEmpty())
            QSKIP("no font installed: nothing to lay out");
        StickData text_stick;
        text_stick.stick_type = StickData::TEXT;
        text_stick.my_line = QLineF(10, 40, 210, 40); // orizzontale
        text_stick.img_angle = -90;                   // convenzione -atan2(dx,dy) per questa direzione
        text_stick.pen = QPen(Qt::black);
        text_stick.text_font = QFont(QFontDatabase::families().first(), 20);

        // pixel non bianchi sotto la spina: il testo corre lungo lo stick, dal lato +y locale
        auto ink_below_line = [](StickData *data){
            QGraphicsScene render_scene;
            render_scene.setSceneRect(0, 0, 300, 200);
            render_scene.addItem(new StickGraphicsItem(data)); // la scena possiede la view
            QImage img(300, 200, QImage::Format_ARGB32);
            img.fill(Qt::white);
            QPainter painter(&img);
            render_scene.render(&painter);
            painter.end();
            int painted = 0;
            for(int y = 46; y < img.height(); y++)
                for(int x = 0; x < img.width(); x++)
                    if(img.pixelColor(x, y) != QColor(Qt::white))
                        painted++;
            return painted;
        };

        StickGraphicsItem measure(&text_stick); // solo per boundingRect (nessuna scena serve)
        QRectF skeleton_br = measure.boundingRect();
        QCOMPARE(ink_below_line(&text_stick), 0); // testo vuoto: solo la spina, niente sotto

        text_stick.text = "the quick brown fox jumps over the lazy dog";
        measure.Refresh(0);
        QVERIFY(measure.boundingRect().height() > skeleton_br.height()); // il testo entra nel br
        QVERIFY(ink_below_line(&text_stick) > 0);                        // ed è davvero dipinto
    }

    // LoadAbr() decodes a Photoshop .abr v2 sampled brush into an ARGB stamp whose
    // alpha is the coverage (255 - stored value). Builds a minimal 2x2 raw brush
    // in memory — the crop/format math is the non-trivial part worth pinning.
    void AbrSampledBrushParses()
    {
        QByteArray bytes;
        {
            QDataStream s(&bytes, QIODevice::WriteOnly);
            s.setByteOrder(QDataStream::BigEndian);
            s << (qint16)2 << (qint16)1;        // version 2, one brush
            // --- one sampled brush block ---
            s << (qint16)2;                     // type = sampled
            s << (qint32)48;                    // block_size (bytes after this field)
            s << (qint32)0;                     // misc
            s << (qint16)25;                    // spacing
            s << (qint32)3;                     // name: 3 UTF-16 units ("AB" + null)
            s << (quint16)'A' << (quint16)'B' << (quint16)0;
            s << (qint8)1;                      // antialiasing
            for(int k = 0; k < 4; k++) s << (qint16)0;          // short_bounds (legacy)
            s << (qint32)0 << (qint32)0 << (qint32)2 << (qint32)2; // bounds t,l,b,r -> 2x2
            s << (qint16)8;                     // depth
            s << (qint8)0;                      // compression = raw
            const uchar px[4] = {0, 64, 128, 255};             // row-major grayscale
            s.writeRawData(reinterpret_cast<const char*>(px), 4);
        }

        QTemporaryFile f;
        QVERIFY(f.open());
        f.write(bytes);
        f.flush();

        QList<AbrBrush> brushes = LoadAbr(f.fileName());
        QCOMPARE(brushes.count(), 1);
        QCOMPARE(brushes[0].name, QStringLiteral("AB"));
        QCOMPARE(brushes[0].stamp.width(), 2);
        QCOMPARE(brushes[0].stamp.height(), 2);
        // coverage = value: 0->0 (none), 255->255 (full)
        QCOMPARE(qAlpha(brushes[0].stamp.pixel(0, 0)), 0);
        QCOMPARE(qAlpha(brushes[0].stamp.pixel(1, 1)), 255);
    }

    // LoadPat() decodes a Photoshop .pat tile: one 8-bit plane per channel, each in its own
    // Virtual Memory Array, interleaved back into an ARGB32 image. Built here to match the
    // framing REAL packs use, which is what the first cut of the reader got wrong:
    //   - the '8BPT' signature and an int16 (not int32) version
    //   - a VMA "channels" field of 24, which is Photoshop's channel CAPACITY and not the
    //     number of planes that follow, so the arrays must be read to the list's end
    //   - RGB and CMYK records side by side (packs are full of CMYK)
    // Mirrors AbrSampledBrushParses() for the sibling format.
    void PatPatternParses()
    {
        // one Virtual Memory Array holding a 2x1 8-bit plane, uncompressed
        auto write_plane = [](QDataStream &s, uchar a, uchar b){
            s << (qint32)1;                 // is_written
            s << (qint32)(23 + 2);          // length: the 23-byte header + 2 samples
            s << (qint32)8;                 // depth
            s << (qint32)0 << (qint32)0 << (qint32)1 << (qint32)2; // bounds t,l,b,r -> 2x1
            s << (qint16)8;                 // pixel_depth
            s << (qint8)0;                  // compression = raw
            const uchar px[2] = {a, b};
            s.writeRawData(reinterpret_cast<const char*>(px), 2);
        };
        // record header + VMA list wrapper around a body built by the caller
        auto write_record = [](QDataStream &s, qint32 mode, const QString &name,
                               const QByteArray &vma_body){
            s << (qint32)1;                 // record version 1 (nessun prefisso di lunghezza)
            s << mode;
            s << (qint16)1 << (qint16)2;    // point height, width
            s << (qint32)(name.length() + 1); // nome: unità UTF-16, terminatore incluso
            for(QChar c : name)
                s << (quint16)c.unicode();
            s << (quint16)0;
            s << (quint8)0;                 // pattern id: pascal string vuota
            s << (qint32)3;                 // VMA list version 3
            s << (qint32)vma_body.size();
            s.writeRawData(vma_body.constData(), vma_body.size());
        };

        QByteArray rgb_body;
        {
            QDataStream s(&rgb_body, QIODevice::WriteOnly);
            s.setByteOrder(QDataStream::BigEndian);
            s << (qint32)0 << (qint32)0 << (qint32)1 << (qint32)2; // rettangolo del tile
            s << (qint32)24;                // CAPACITÀ, non conteggio: come i file veri
            write_plane(s, 255, 0);         // R
            write_plane(s, 0, 128);         // G
            write_plane(s, 0, 0);           // B
            for(int slot = 0; slot < 21; slot++)
                s << (qint32)0;             // gli slot restanti, non scritti
        }
        QByteArray cmyk_body;
        {
            QDataStream s(&cmyk_body, QIODevice::WriteOnly);
            s.setByteOrder(QDataStream::BigEndian);
            s << (qint32)0 << (qint32)0 << (qint32)1 << (qint32)2;
            s << (qint32)24;
            // CMYK memorizzato INVERTITO: 255 = nessun inchiostro
            write_plane(s, 255, 0);         // C: pixel 0 senza ciano, pixel 1 ciano pieno
            write_plane(s, 255, 255);       // M: niente
            write_plane(s, 255, 255);       // Y: niente
            write_plane(s, 255, 255);       // K: niente
            for(int slot = 0; slot < 20; slot++)
                s << (qint32)0;
        }

        QByteArray bytes;
        {
            QDataStream s(&bytes, QIODevice::WriteOnly);
            s.setByteOrder(QDataStream::BigEndian);
            s.writeRawData("8BPT", 4);      // firma del contenitore
            s << (qint16)1;                 // version, a 16 bit
            s << (qint32)2;                 // due pattern
            write_record(s, 3, QStringLiteral("AB"), rgb_body);   // RGB
            write_record(s, 4, QStringLiteral("CM"), cmyk_body);  // CMYK
        }

        QTemporaryFile f;
        QVERIFY(f.open());
        f.write(bytes);
        f.flush();

        QList<PatPattern> patterns = LoadPat(f.fileName());
        QCOMPARE(patterns.count(), 2);
        QCOMPARE(patterns[0].name, QStringLiteral("AB"));
        QCOMPARE(patterns[0].tile.width(), 2);
        QCOMPARE(patterns[0].tile.height(), 1);
        // i piani si reinterlacciano nell'ordine R,G,B; nessun alpha scritto -> opaco
        QCOMPARE(patterns[0].tile.pixel(0, 0), qRgba(255, 0, 0, 255));
        QCOMPARE(patterns[0].tile.pixel(1, 0), qRgba(0, 128, 0, 255));
        // CMYK: senza inchiostro è bianco, ciano pieno è (0,255,255)
        QCOMPARE(patterns[1].name, QStringLiteral("CM"));
        QCOMPARE(patterns[1].tile.pixel(0, 0), qRgba(255, 255, 255, 255));
        QCOMPARE(patterns[1].tile.pixel(1, 0), qRgba(0, 255, 255, 255));

        // un contenitore senza la firma non è un .pat: nessun tile, nessun crash
        QByteArray unsigned_bytes = bytes;
        unsigned_bytes.replace(0, 4, "XXXX");
        QTemporaryFile bad;
        QVERIFY(bad.open());
        bad.write(unsigned_bytes);
        bad.flush();
        QVERIFY(LoadPat(bad.fileName()).isEmpty());
    }

    // The pattern/gradient/image fills need no StickData field and no serialization code of
    // their own: they live inside the QPen/QBrush that operator<</operator>> already write
    // whole. This pins that — if the fill ever grows a hand-rolled format, this test says so.
    void GradientAndTextureFillsRoundTrip()
    {
        QImage tile(2, 2, QImage::Format_ARGB32);
        tile.fill(qRgba(10, 20, 30, 255));
        tile.setPixel(1, 1, qRgba(200, 100, 50, 128));

        QLinearGradient gradient(QPointF(0, 0), QPointF(1, 1));
        gradient.setCoordinateMode(QGradient::ObjectMode); // come lo costruisce GradientDialog
        gradient.setSpread(QGradient::ReflectSpread);
        gradient.setStops({ QGradientStop(0.0, QColor(255, 0, 0)),
                            QGradientStop(0.4, QColor(0, 255, 0, 90)),
                            QGradientStop(1.0, QColor(0, 0, 255)) });

        StickData source;
        source.stick_type = StickData::RECT;
        source.my_line = QLineF(0, 0, 0, 100);
        source.brush = QBrush(gradient);        // riempimento: gradiente
        source.pen = QPen(QBrush(tile), 5.0);   // contorno: tile (pattern/immagine)

        QByteArray bytes;
        {
            QDataStream out(&bytes, QIODevice::WriteOnly);
            out << source;
        }
        StickData loaded;
        {
            QDataStream in(&bytes, QIODevice::ReadOnly);
            in >> loaded;
        }

        QCOMPARE(loaded.brush.style(), Qt::LinearGradientPattern);
        QVERIFY(loaded.brush.gradient() != nullptr);
        QCOMPARE(loaded.brush.gradient()->stops(), gradient.stops());
        QCOMPARE(loaded.brush.gradient()->spread(), QGradient::ReflectSpread);
        QCOMPARE(loaded.brush.gradient()->coordinateMode(), QGradient::ObjectMode);
        QCOMPARE(loaded.pen.brush().style(), Qt::TexturePattern);
        QCOMPARE(loaded.pen.brush().textureImage().size(), tile.size());
        QCOMPARE(loaded.pen.brush().textureImage().pixel(1, 1), tile.pixel(1, 1));
        QCOMPARE(loaded.pen.widthF(), 5.0);

        // Clone() deep-copies the same fields with no stream involved
        StickData *clone = source.Clone();
        QCOMPARE(clone->brush.style(), Qt::LinearGradientPattern);
        QCOMPARE(clone->brush.gradient()->stops(), gradient.stops());
        QCOMPARE(clone->pen.brush().style(), Qt::TexturePattern);
        delete clone;
    }

    // StickData::brush_follows_stick anchors a texture/gradient to the stick or to the scene.
    // What it has to compensate for differs per stick type AND per brush style, which is the
    // part worth pinning:
    //   - LINE/POLYGON/MULTILINE paint in scene coordinates, the rest inside the stick's own
    //     rotated frame, so the two families need OPPOSITE corrections;
    //   - a texture needs the whole frame, while an ObjectMode gradient is already anchored
    //     to the shape's bounding box and needs the rotation ONLY — composing the
    //     translation too slides it off the shape and the fill goes flat — taken about the
    //     CENTRE of that box, since the transform of an ObjectMode gradient acts in the box's
    //     own 0..1 space whose origin is its top-left corner (a corner-pivoted rotation swings
    //     the axis off the shape: that was the "gradient turns the wrong way" bug).
    void BrushAnchoringCompensatesPerTypeAndStyle()
    {
        QLinearGradient gradient(QPointF(0, 0), QPointF(1, 0));
        gradient.setCoordinateMode(QGradient::ObjectMode);
        gradient.setStops({ QGradientStop(0.0, Qt::red), QGradientStop(1.0, Qt::blue) });
        QImage tile(4, 4, QImage::Format_ARGB32);
        tile.fill(Qt::green);

        // --- LINE: dipinge in coordinate di scena, quindi "segue" richiede una correzione
        StickData line;
        line.stick_type = StickData::LINE;
        // inclinata davvero di 25°: il frame di una LINE si legge dalla linea, non da img_angle
        // (che una LINE non tiene aggiornato: non è nemmeno nel suo record)
        line.my_line = QLineF(QPointF(30, 40), QPointF(30, 40) + QTransform().rotate(25).map(QPointF(0, 100)));
        line.img_angle = 25;
        StickGraphicsItem line_view(&line);

        line.brush_follows_stick = true;
        QTransform textured = line_view.AlignBrush(QBrush(tile)).transform();
        QVERIFY(!textured.isIdentity());
        QCOMPARE(textured.dx(), 30.0);          // la texture porta anche la traslazione
        QCOMPARE(textured.dy(), 40.0);
        QTransform graded = line_view.AlignBrush(QBrush(gradient)).transform();
        QVERIFY(!graded.isIdentity());
        // il gradiente ObjectMode prende SOLO la rotazione, e attorno al centro del box 0..1:
        // (0.5,0.5) resta fermo...
        QPointF box_centre = graded.map(QPointF(0.5, 0.5));
        QVERIFY(qAbs(box_centre.x() - 0.5) < 1e-9);
        QVERIFY(qAbs(box_centre.y() - 0.5) < 1e-9);
        // ...mentre un punto sull'asse del gradiente gira per davvero
        QVERIFY(QLineF(graded.map(QPointF(1.0, 0.5)), QPointF(1.0, 0.5)).length() > 0.1);
        // e la traslazione dello stick NON entra: sarebbe il difetto che appiattisce il fill
        QVERIFY(qAbs(graded.dx()) < 1.0);
        QVERIFY(qAbs(graded.dy()) < 1.0);

        line.brush_follows_stick = false;       // la texture è già ancorata alla scena
        QVERIFY(line_view.AlignBrush(QBrush(tile)).transform().isIdentity());
        // il gradiente NO: un ObjectMode è ancorato al bounding box della FORMA per
        // definizione, quindi non seguire lo stick richiede di riesprimerlo in LogicalMode
        // (nessuna scena qui -> il rettangolo di ancoraggio è il quadrato unitario, quindi il
        // transform resta l'identità, ma il coordinateMode è la prova del cambio)
        const QBrush unpinned = line_view.AlignBrush(QBrush(gradient));
        QVERIFY(unpinned.gradient() != nullptr);
        QCOMPARE(unpinned.gradient()->coordinateMode(), QGradient::LogicalMode);
        QCOMPARE(unpinned.gradient()->stops(), gradient.stops()); // stessi colori, altro ancoraggio

        // --- RECT: il painter è già nel frame locale, quindi il caso è esattamente opposto
        StickData rect;
        rect.stick_type = StickData::RECT;
        rect.my_line = QLineF(30, 40, 30, 140);
        rect.img_angle = 25;
        StickGraphicsItem rect_view(&rect);

        rect.brush_follows_stick = true;        // segue per costruzione
        QVERIFY(rect_view.AlignBrush(QBrush(tile)).transform().isIdentity());
        QVERIFY(rect_view.AlignBrush(QBrush(gradient)).transform().isIdentity());
        QCOMPARE(rect_view.AlignBrush(QBrush(gradient)).gradient()->coordinateMode(),
                 QGradient::ObjectMode);        // e resta ObjectMode: è ciò che lo fa seguire
        rect.brush_follows_stick = false;
        QVERIFY(!rect_view.AlignBrush(QBrush(tile)).transform().isIdentity());
        QVERIFY(!rect_view.AlignBrush(QBrush(gradient)).transform().isIdentity());
        QCOMPARE(rect_view.AlignBrush(QBrush(gradient)).gradient()->coordinateMode(),
                 QGradient::LogicalMode);

        // --- una tinta unita non ha geometria da ancorare: mai toccata, in nessun caso
        QVERIFY(rect_view.AlignBrush(QBrush(Qt::green)).transform().isIdentity());
        QVERIFY(line_view.AlignBrush(QBrush(Qt::NoBrush)).transform().isIdentity());

        // --- e il flag è persistente (record version 4)
        StickData source;
        source.stick_type = StickData::RECT;
        source.brush = QBrush(gradient);
        source.brush_follows_stick = false;
        QByteArray bytes;
        {
            QDataStream out(&bytes, QIODevice::WriteOnly);
            out << source;
        }
        StickData loaded;
        {
            QDataStream in(&bytes, QIODevice::ReadOnly);
            in >> loaded;
        }
        QCOMPARE(loaded.brush_follows_stick, false);
        StickData *clone = source.Clone();
        QCOMPARE(clone->brush_follows_stick, false);
        delete clone;
    }

    // A texture's scale/angle/offset live in QBrush::transform() and nowhere else — no
    // StickData field, so they persist for free. TextureXf is the editable form of that
    // matrix, and the numeric options dialog and the on-canvas arrow handle BOTH go through
    // it, so a lossy conversion would silently corrupt a texture on every edit.
    void TextureTransformRoundTripsThroughTextureXf()
    {
        QImage tile(8, 4, QImage::Format_ARGB32);
        tile.fill(Qt::magenta);

        TextureXf source;
        source.scale = 0.375;
        source.angle = -117.5;
        source.offset = QPointF(-23.5, 61.25);

        QBrush brush(tile);
        WriteTextureXf(&brush, source);
        const TextureXf back = ReadTextureXf(brush);
        QVERIFY(qAbs(back.scale - source.scale) < 1e-9);
        QVERIFY(qAbs(back.angle - source.angle) < 1e-9);
        QCOMPARE(back.offset, source.offset);

        // uno scale zero renderebbe la matrice singolare (Qt non disegnerebbe nulla, e
        // l'angolo non sarebbe più recuperabile): va clampato, non accettato
        TextureXf degenerate;
        degenerate.scale = 0;
        degenerate.angle = 40;
        QBrush clamped(tile);
        WriteTextureXf(&clamped, degenerate);
        QVERIFY(clamped.transform().isInvertible());
        QVERIFY(qAbs(ReadTextureXf(clamped).angle - 40.0) < 1e-6);

        // un brush senza transform legge l'identità, non una matrice degenere
        const TextureXf plain = ReadTextureXf(QBrush(tile));
        QCOMPARE(plain.scale, 1.0);
        QCOMPARE(plain.angle, 0.0);
        QCOMPARE(plain.offset, QPointF(0, 0));

        // il transform viaggia col brush attraverso lo stream, senza codice dedicato
        StickData stick;
        stick.stick_type = StickData::RECT;
        stick.brush = brush;
        stick.texture_tiled = false;      // questo invece è un campo (record version 5)
        QByteArray bytes;
        {
            QDataStream out(&bytes, QIODevice::WriteOnly);
            out << stick;
        }
        StickData loaded;
        {
            QDataStream in(&bytes, QIODevice::ReadOnly);
            in >> loaded;
        }
        QCOMPARE(loaded.texture_tiled, false);
        const TextureXf streamed = ReadTextureXf(loaded.brush);
        QVERIFY(qAbs(streamed.scale - source.scale) < 1e-9);
        QVERIFY(qAbs(streamed.angle - source.angle) < 1e-9);
        QCOMPARE(streamed.offset, source.offset);
        StickData *cloned = stick.Clone();
        QCOMPARE(cloned->texture_tiled, false);
        QVERIFY(qAbs(ReadTextureXf(cloned->brush).angle - source.angle) < 1e-9);
        delete cloned;
    }

    // The three Style-column check boxes depend on what the SELECTED STICK is painted with, and
    // that changes with no selection change at all: an Apply button swaps a solid fill for a
    // gradient while the same stick stays selected. UpdateSliders() only runs on a selection
    // change, so they kept the enablement computed while the fill was still solid and stayed
    // greyed out — which reads exactly like a check box that ignores clicks. Pins the refresh.
    void ApplyingAGradientEnablesTheStyleCheckBoxes()
    {
        AddFrame();
        DrawStick(QPointF(200, 100), QPointF(200, 200));
        StickData *stick = CurrentStickFigure()->stick_list.last();
        stick->stick_type = StickData::RECT;
        stick->brush = QBrush(Qt::green);      // tinta unita: niente da ancorare né da puntare
        stick->pen = QPen(Qt::black, 2);
        CurrentStickFigure()->current_stick = stick;

        // il binario di test non linka widget.cpp, quindi le caselle sono nulle: creale qui, che
        // è l'unico modo di verificare l'abilitazione senza la UI vera. I globali vanno rimessi a
        // nullptr da un DISTRUTTORE e non a mano in fondo: un QVERIFY che fallisce ritorna
        // subito, e le caselle sono sullo stack — lasciarli appesi faceva segfaultare ogni test
        // successivo (UpdateSliders() li dereferenzia), mascherando l'errore vero
        QCheckBox follows, fill_arrow, stroke_arrow;
        struct Restore {
            ~Restore(){
                brush_follows_check = nullptr;
                fill_texture_arrow_check = nullptr;
                stroke_texture_arrow_check = nullptr;
            }
        } restore_globals;
        brush_follows_check = &follows;
        fill_texture_arrow_check = &fill_arrow;
        stroke_texture_arrow_check = &stroke_arrow;

        view->my_animation->UpdateStyleControls();
        QVERIFY(!follows.isEnabled());         // tinta unita da entrambi i lati
        QVERIFY(!fill_arrow.isEnabled());
        QVERIFY(!stroke_arrow.isEnabled());

        // scegli un gradiente come pennello CORRENTE e premi Apply, senza toccare la selezione:
        // è la sequenza che lasciava le caselle spente
        QLinearGradient gradient(QPointF(0, 0), QPointF(1, 0));
        gradient.setCoordinateMode(QGradient::ObjectMode);
        gradient.setStops({ QGradientStop(0.0, Qt::red), QGradientStop(1.0, Qt::blue) });
        view->my_brush = QBrush(gradient);
        view->SetGraphics(false, ATTRIBUTE_BRUSHCOLOR); // copia call site: on_setBrushColorBtn_clicked()

        QCOMPARE(CurrentFrame()->CurrentStick()->brush.style(), Qt::LinearGradientPattern);
        QVERIFY(follows.isEnabled());          // il riempimento ha una geometria da ancorare
        QVERIFY(fill_arrow.isEnabled());
        QVERIFY(!stroke_arrow.isEnabled());    // il contorno è ancora una tinta unita

        // e la freccia esiste per davvero, non solo la casella: un gradiente non tiene la sua
        // collocazione in QBrush::transform() ma nella propria geometria
        view->show_fill_texture_arrow = true;
        QPointF tail, tip;
        QVERIFY(view->TextureArrowPoints(true, &tail, &tip));
        QVERIFY(QLineF(tail, tip).length() > 1.0);
        view->show_fill_texture_arrow = false;
    }

    // The arrow handle drives BOTH brush kinds, through completely different fields: a texture's
    // placement is QBrush::transform(), a gradient's is its own geometry (start/finalStop, or
    // centre/radius/focus). Editing a gradient through its transform is not an option — for an
    // ObjectMode gradient that transform acts in the 0..1 box space, so a scene-unit offset would
    // mean that many whole bounding boxes. This pins the gradient half round-tripping.
    void GradientPlacementRoundTripsThroughTextureXf()
    {
        QLinearGradient linear(QPointF(0.2, 0.5), QPointF(0.8, 0.5)); // asse orizzontale centrato
        linear.setCoordinateMode(QGradient::ObjectMode);
        linear.setSpread(QGradient::ReflectSpread);
        linear.setStops({ QGradientStop(0.0, Qt::red), QGradientStop(1.0, Qt::blue) });

        // l'asse parte centrato: offset nullo, angolo 0, lunghezza 0.6
        const TextureXf read_linear = ReadGradientXf(QBrush(linear));
        QVERIFY(qAbs(read_linear.offset.x()) < 1e-9);
        QVERIFY(qAbs(read_linear.offset.y()) < 1e-9);
        QVERIFY(qAbs(read_linear.angle) < 1e-9);
        QVERIFY(qAbs(read_linear.scale - 0.6) < 1e-9);

        TextureXf moved;
        moved.offset = QPointF(0.15, -0.05);
        moved.angle = 33.0;
        moved.scale = 0.4;
        QBrush brush(linear);
        WriteGradientXf(&brush, moved);
        const TextureXf back = ReadGradientXf(brush);
        QVERIFY(QLineF(back.offset, moved.offset).length() < 1e-9);
        QVERIFY(qAbs(back.angle - moved.angle) < 1e-9);
        QVERIFY(qAbs(back.scale - moved.scale) < 1e-9);
        // e tutto ciò che NON è geometria sopravvive alla ricostruzione: perdere il
        // coordinateMode sgancerebbe di nascosto il riempimento (vedi AlignBrush)
        QVERIFY(brush.gradient() != nullptr);
        QCOMPARE(brush.gradient()->coordinateMode(), QGradient::ObjectMode);
        QCOMPARE(brush.gradient()->spread(), QGradient::ReflectSpread);
        QCOMPARE(brush.gradient()->stops(), linear.stops());

        // radiale: la scala è il DIAMETRO, e l'angolo ri-PUNTA il fuoco senza avvicinarlo
        QRadialGradient radial(QPointF(0.5, 0.5), 0.25, QPointF(0.6, 0.5), 0.0);
        radial.setCoordinateMode(QGradient::ObjectMode);
        radial.setStops({ QGradientStop(0.0, Qt::white), QGradientStop(1.0, Qt::black) });
        QBrush radial_brush(radial);
        QVERIFY(qAbs(ReadGradientXf(radial_brush).scale - 0.5) < 1e-9);
        TextureXf aimed;
        aimed.angle = 90.0;
        aimed.scale = 0.5;
        WriteGradientXf(&radial_brush, aimed);
        const QRadialGradient *turned =
                static_cast<const QRadialGradient*>(radial_brush.gradient());
        QVERIFY(qAbs(turned->centerRadius() - 0.25) < 1e-9);
        // distanza del fuoco invariata (0.1), direzione ora a 90 gradi in senso orario
        QVERIFY(qAbs(QLineF(turned->center(), turned->focalPoint()).length() - 0.1) < 1e-9);
        QVERIFY(qAbs(turned->focalPoint().y() - (turned->center().y() + 0.1)) < 1e-9);

        // una tinta unita non ha un gradiente: entrambe le direzioni sono inerti
        QBrush solid(Qt::green);
        WriteGradientXf(&solid, moved);
        QCOMPARE(solid.style(), Qt::SolidPattern);
        QCOMPARE(ReadGradientXf(solid).scale, 1.0);
    }

    // A texture brush ignores its QBrush::color() when rendering, which leaves that colour's
    // ALPHA as a field the brush already has, already streams, and otherwise never uses — so the
    // opacity sliders write the texture's opacity there, exactly as they write the colour itself
    // for a solid fill. Rendered, because the claim is that it reaches the canvas; and the
    // OUTLINE must not fade with it, which is the reason FillAndStroke() splits the passes.
    void TextureFillHonoursOpacityWithoutFadingTheOutline()
    {
        QImage tile(4, 4, QImage::Format_ARGB32);
        tile.fill(Qt::blue);

        StickData rect;
        rect.stick_type = StickData::RECT;
        rect.my_line = QLineF(100, 60, 100, 140);
        rect.img_w_scale = 60;
        rect.pen = QPen(Qt::black, 4);
        rect.brush = QBrush(tile);

        // il riempimento al centro, il contorno sul bordo destro della forma (100+30 = 130)
        auto sample = [](StickData *data, const QPoint &at){
            QGraphicsScene render_scene;
            render_scene.setSceneRect(0, 0, 200, 200);
            render_scene.addItem(new StickGraphicsItem(data)); // la scena possiede la view
            QImage img(200, 200, QImage::Format_ARGB32);
            img.fill(Qt::white);
            QPainter painter(&img);
            render_scene.render(&painter, QRectF(0, 0, 200, 200), QRectF(0, 0, 200, 200));
            painter.end();
            return img.pixelColor(at);
        };
        const QPoint inside(100, 100), on_outline(130, 100);

        QCOMPARE(StickGraphicsItem::FillOpacity(rect.brush), 1.0); // QBrush(tile) nasce opaco
        const QColor opaque_fill = sample(&rect, inside);
        const QColor opaque_edge = sample(&rect, on_outline);
        QCOMPARE(opaque_fill, QColor(Qt::blue));
        QCOMPARE(opaque_edge, QColor(Qt::black));

        // mezza opacità, scritta dove la scrivono gli slider: l'alpha del colore del brush
        QColor tint = rect.brush.color();
        tint.setAlphaF(0.5);
        rect.brush.setColor(tint);
        QVERIFY(qAbs(StickGraphicsItem::FillOpacity(rect.brush) - 0.5) < 0.01);
        const QColor faded_fill = sample(&rect, inside);
        // blu al 50% su bianco: schiarito verso il bianco, ma ancora blu
        QVERIFY(faded_fill != QColor(Qt::blue));
        QVERIFY(faded_fill.blue() > faded_fill.red());
        QVERIFY(faded_fill.red() > 80);
        // ...e il contorno è rimasto nero pieno: FillAndStroke lo disegna fuori dal passaggio
        // sbiadito, altrimenti sarebbe grigio
        QCOMPARE(sample(&rect, on_outline), opaque_edge);

        // l'alpha viaggia col brush attraverso lo stream, come tutto il resto di un QBrush
        QByteArray bytes;
        {
            QDataStream out(&bytes, QIODevice::WriteOnly);
            out << rect;
        }
        StickData loaded;
        {
            QDataStream in(&bytes, QIODevice::ReadOnly);
            in >> loaded;
        }
        QVERIFY(qAbs(StickGraphicsItem::FillOpacity(loaded.brush) - 0.5) < 0.01);
        // una tinta unita e un gradiente non passano da qui: la loro trasparenza è nel colore
        // e nei singoli stop
        QCOMPARE(StickGraphicsItem::FillOpacity(QBrush(QColor(0, 0, 0, 10))), 1.0);
    }

    // Two pieces of Style-column state that used to survive a change of fill and quietly apply to
    // the next one: the opacity, which the sliders wrote only into the CURRENT paint (so nothing
    // happened to the selected stick until an Apply press — indistinguishable from the opacity
    // being ignored), and StickData::texture_tiled, which only the image dialog could set and
    // which then rode along onto every later fill, a library pattern included.
    void OpacityAndTilingApplyToTheSelectedStickAndDoNotLeak()
    {
        AddFrame();
        DrawStick(QPointF(250, 120), QPointF(250, 220));
        StickData *stick = CurrentStickFigure()->stick_list.last();
        stick->stick_type = StickData::RECT;
        stick->img_w_scale = 40;
        QImage tile(8, 8, QImage::Format_ARGB32);
        tile.fill(Qt::darkCyan);
        stick->brush = QBrush(tile);
        stick->pen = QPen(Qt::black, 2);
        CurrentStickFigure()->current_stick = stick;

        // --- l'opacità arriva sullo stick, non solo sul pennello corrente. Replica di
        // Widget::SetPaintOpacity(true, percent, true) (widget.cpp), il corpo dello slider.
        auto set_fill_opacity = [this](int percent, bool &latch){
            StickData *cs = CurrentFrame()->CurrentStick();
            QVERIFY(cs != nullptr);
            QVERIFY(cs->brush.style() == Qt::TexturePattern);
            if(!latch){
                view->StoreUndo(CMD_SIMPLE); // un solo passo per tutto il trascinamento
                latch = true;
            }
            QColor tint = cs->brush.color();
            tint.setAlphaF(percent / 100.0);
            cs->brush.setColor(tint);
        };
        bool drag_latch = false;
        const int undo_before = view->undo_stack->index();
        for(int percent : { 90, 70, 40 })   // un trascinamento: tre valueChanged di fila
            set_fill_opacity(percent, drag_latch);
        drag_latch = false;                // sliderReleased

        stick = CurrentFrame()->CurrentStick();
        QVERIFY(qAbs(StickGraphicsItem::FillOpacity(stick->brush) - 0.4) < 0.01);
        QCOMPARE(view->undo_stack->index(), undo_before + 1); // UN solo passo, non tre
        view->undo_stack->undo();
        QVERIFY(qAbs(StickGraphicsItem::FillOpacity(CurrentFrame()->CurrentStick()->brush) - 1.0)
                < 0.01);
        view->undo_stack->redo();

        // --- e il tiling non cola sul riempimento successivo. Il flag è per-stick, ma
        // SetGraphics() lo copia da my_texture_tiled: dopo un'immagine non ripetuta, un pattern
        // applicato dopo veniva ritagliato a una sola tile senza che nulla lo dicesse.
        stick = CurrentFrame()->CurrentStick();
        view->my_texture_tiled = false;              // com'era dopo un'immagine con Tile spento
        view->my_brush = QBrush(tile);
        view->SetGraphics(false, ATTRIBUTE_BRUSHCOLOR);
        QCOMPARE(CurrentFrame()->CurrentStick()->texture_tiled, false);

        // "il riempimento viene ritagliato a una sola istanza" si legge da SingleInstancePath().
        // Su una COPIA dei soli campi che le servono: avvolgere lo stick vivo in una seconda
        // StickGraphicsItem gli ruberebbe il back-pointer view (vedi CLAUDE.md)
        auto clips_to_one_tile = [](const StickData *from){
            StickData probe;
            probe.stick_type = from->stick_type;
            probe.my_line = from->my_line;
            probe.img_angle = from->img_angle;
            probe.brush_follows_stick = from->brush_follows_stick;
            probe.texture_tiled = from->texture_tiled;
            StickGraphicsItem probe_view(&probe);
            return !probe_view.SingleInstancePath(from->brush).isEmpty();
        };
        QVERIFY(clips_to_one_tile(CurrentFrame()->CurrentStick()));

        // la casella della colonna Style è la via per rimetterlo: replica del suo slot
        // (Widget::BuildStyleCombos()), che è ciò che prima non esisteva per un pattern
        view->my_texture_tiled = true;
        StickData *current = CurrentFrame()->CurrentStick();
        view->StoreUndo(CMD_SIMPLE);
        current->texture_tiled = true;
        QVERIFY(!clips_to_one_tile(current)); // niente da ritagliare: la tile ripete
    }

    // The opacity sliders used to be DISABLED for a gradient, on the grounds that its transparency
    // belongs per stop. It does — but that is where the number can live, not a reason there cannot
    // be one: WritePaintOpacity() scales the stops relative to the most opaque, so the ratios the
    // user dialled survive and the slider still reads one value. It has to be the stops and not
    // QBrush::color(), which is where a solid and a texture keep it: QDataStream restores that
    // colour for those two but rebuilds a gradient from its stops and drops it, so an alpha parked
    // there would vanish on save. That is the half this pins hardest.
    void GradientOpacityLivesInTheStopsAndTheSliderIsEnabled()
    {
        QLinearGradient gradient(QPointF(0, 0), QPointF(1, 0));
        gradient.setCoordinateMode(QGradient::ObjectMode);
        gradient.setSpread(QGradient::ReflectSpread);
        // due stop già non uniformi: il rapporto 255:128 è quel che deve sopravvivere
        gradient.setStops({ QGradientStop(0.0, QColor(255, 0, 0, 255)),
                            QGradientStop(1.0, QColor(0, 0, 255, 128)) });
        QBrush brush(gradient);
        QCOMPARE(ReadPaintOpacity(brush), 1.0);       // il picco è pieno

        WritePaintOpacity(&brush, 0.5);
        QVERIFY(qAbs(ReadPaintOpacity(brush) - 0.5) < 0.01);
        QVERIFY(brush.gradient() != nullptr);
        const QGradientStops faded = brush.gradient()->stops();
        QCOMPARE(faded.size(), 2);
        QVERIFY(qAbs(faded[0].second.alphaF() - 0.5) < 0.01);
        QVERIFY(qAbs(faded[1].second.alphaF() - 0.25) < 0.02); // metà di metà: rapporto invariato
        // e nulla che non sia un alpha è cambiato
        QCOMPARE(brush.gradient()->coordinateMode(), QGradient::ObjectMode);
        QCOMPARE(brush.gradient()->spread(), QGradient::ReflectSpread);
        QCOMPARE(faded[0].second.red(), 255);
        // assoluta, non composta: riscrivere lo stesso valore non sbiadisce due volte
        WritePaintOpacity(&brush, 0.5);
        QVERIFY(qAbs(brush.gradient()->stops()[1].second.alphaF() - 0.25) < 0.02);

        // il salvataggio: è qui che l'alpha del COLORE del brush si perdeva
        StickData rect;
        rect.stick_type = StickData::RECT;
        rect.my_line = QLineF(100, 60, 100, 140);
        rect.brush = brush;
        QColor decoy = rect.brush.color();            // la strada vecchia, per contrasto
        decoy.setAlphaF(0.5);
        rect.brush.setColor(decoy);
        QByteArray bytes;
        {
            QDataStream out(&bytes, QIODevice::WriteOnly);
            out << rect;
        }
        StickData loaded;
        {
            QDataStream in(&bytes, QIODevice::ReadOnly);
            in >> loaded;
        }
        QVERIFY(qAbs(ReadPaintOpacity(loaded.brush) - 0.5) < 0.02);  // gli stop ci sono ancora
        QCOMPARE(loaded.brush.color().alphaF(), 1.0);                // il colore no: era una via cieca

        // ...mentre una tinta unita e una texture tengono l'opacità nel colore, e lo stesso
        // accessore le legge: un solo concetto per tutti e tre i tipi di pennello
        QBrush solid(QColor(0, 200, 0));
        WritePaintOpacity(&solid, 0.3);
        QVERIFY(qAbs(ReadPaintOpacity(solid) - 0.3) < 0.01);
        QCOMPARE(solid.color().green(), 200);
        QImage tile(4, 4, QImage::Format_ARGB32);
        tile.fill(Qt::blue);
        QBrush texture(tile);
        WritePaintOpacity(&texture, 0.3);
        QVERIFY(qAbs(ReadPaintOpacity(texture) - 0.3) < 0.01);
        QVERIFY(qAbs(StickGraphicsItem::FillOpacity(texture) - 0.3) < 0.01);
        // un gradiente non passa dall'opacità del painter: Qt legge già l'alpha degli stop, e
        // sbiadirlo una seconda volta lo eleverebbe al quadrato
        QCOMPARE(StickGraphicsItem::FillOpacity(brush), 1.0);

        // e lo slider non è più spento su un gradiente. Le caselle/slider sono nulli nel binario
        // di test (non linka widget.cpp): creali qui e rimettili a nullptr da un DISTRUTTORE, o un
        // QVERIFY che fallisce li lascia appesi allo stack e fa segfaultare i test successivi
        AddFrame();
        DrawStick(QPointF(300, 120), QPointF(300, 220));
        StickData *stick = CurrentStickFigure()->stick_list.last();
        stick->stick_type = StickData::RECT;
        stick->img_w_scale = 40;
        stick->pen = QPen(Qt::black, 2);
        stick->brush = brush;                          // gradiente al 50%
        CurrentStickFigure()->current_stick = stick;

        QSlider fill_slider, stroke_slider;
        QSpinBox fill_box, stroke_box;
        struct Restore {
            ~Restore(){
                brush_opacity_slider = nullptr; brush_opacity_spinbox = nullptr;
                pen_opacity_slider = nullptr;   pen_opacity_spinbox = nullptr;
            }
        } restore_globals;
        for(QSlider *s : { &fill_slider, &stroke_slider }) s->setRange(0, 100);
        for(QSpinBox *b : { &fill_box, &stroke_box })      b->setRange(0, 100);
        brush_opacity_slider = &fill_slider;  brush_opacity_spinbox = &fill_box;
        pen_opacity_slider = &stroke_slider;  pen_opacity_spinbox = &stroke_box;

        view->my_animation->UpdateStyleControls();
        QVERIFY(fill_slider.isEnabled());              // prima era spento per un gradiente
        QCOMPARE(fill_slider.value(), 50);             // e l'eco legge il picco degli stop
        QCOMPARE(fill_box.value(), 50);

        // il vuoto resta l'unico caso senza nulla da sbiadire
        stick->brush = QBrush(Qt::NoBrush);
        view->my_animation->UpdateStyleControls();
        QVERIFY(!fill_slider.isEnabled());
    }

    // StickGraphicsItem::TextureToScene() is what the tile -> scene mapping actually is, and
    // both the non-tiling clip and the arrow handle depend on it agreeing with AlignBrush():
    // for a scene-anchored texture the brush transform IS the whole mapping (AlignBrush has
    // cancelled the stick's frame out), for a stick-anchored one the stick's frame composes on
    // top. Also pins that texture_tiled only ever acts on a texture.
    void TextureToSceneMatchesTheFrameAlignBrushChose()
    {
        QImage tile(4, 4, QImage::Format_ARGB32);
        tile.fill(Qt::cyan);
        QBrush brush(tile);
        TextureXf xf;
        xf.scale = 2.0;
        WriteTextureXf(&brush, xf);

        StickData rect;
        rect.stick_type = StickData::RECT;
        rect.my_line = QLineF(60, 80, 60, 180);
        rect.img_angle = 0;                    // nessuna rotazione: la traslazione si legge diretta
        StickGraphicsItem rect_view(&rect);

        rect.brush_follows_stick = false;
        QCOMPARE(rect_view.TextureToScene(brush), brush.transform());

        rect.brush_follows_stick = true;
        const QTransform followed = rect_view.TextureToScene(brush);
        // la tile parte dall'origine dello stick (P1) e vale il doppio dei suoi pixel
        QCOMPARE(followed.map(QPointF(0, 0)), QPointF(60, 80));
        QCOMPARE(followed.map(QPointF(4, 4)), QPointF(68, 88));

        // un gradiente non ha una tile da mappare, e una tinta unita nemmeno
        QLinearGradient gradient(QPointF(0, 0), QPointF(1, 0));
        gradient.setCoordinateMode(QGradient::ObjectMode);
        QVERIFY(rect_view.TextureToScene(QBrush(gradient)).isIdentity());
        QVERIFY(rect_view.TextureToScene(QBrush(Qt::red)).isIdentity());
    }

    // brush_follows_stick == false has to mean the fill STAYS PUT while the stick moves over it,
    // and for a gradient that is not something a brush transform can deliver: ObjectMode means
    // "relative to the painted shape's bounding box", so the box travels with the stick and the
    // gradient with it however the transform is composed. Compensating the rotation fixes only
    // the DIRECTION — the gradient still visibly rode along, which is the bug this pins.
    // Rendered, not asserted on a matrix: the claim is about what lands on the canvas.
    void UnanchoredGradientStaysPutWhenTheStickMoves()
    {
        QLinearGradient gradient(QPointF(0, 0), QPointF(1, 0)); // asse orizzontale, nero->bianco
        gradient.setCoordinateMode(QGradient::ObjectMode);
        gradient.setStops({ QGradientStop(0.0, Qt::black), QGradientStop(1.0, Qt::white) });

        StickData rect;
        rect.stick_type = StickData::RECT;
        rect.my_line = QLineF(100, 100, 100, 180);  // lungo 80, verso il basso
        rect.img_w_scale = 80;                      // largo 80: la forma ruota su una zona ampia
        rect.brush = QBrush(gradient);
        rect.pen = QPen(Qt::NoPen);                 // solo il riempimento: nessun contorno a sporcare

        // (80,120) cade dentro la forma sia a 0 che a 90 gradi (footprint x 60..140 / y 100..180
        // contro x 20..100 / y 60..140), quindi è il punto su cui la domanda ha senso
        const QPoint probe(80, 120);
        auto colour_at_probe = [&probe](StickData *data){
            QGraphicsScene render_scene;
            render_scene.setSceneRect(0, 0, 200, 200);
            render_scene.addItem(new StickGraphicsItem(data)); // la scena possiede la view
            QImage img(200, 200, QImage::Format_ARGB32);
            img.fill(Qt::red);                                 // rosso = nulla dipinto qui
            QPainter painter(&img);
            render_scene.render(&painter, QRectF(0, 0, 200, 200), QRectF(0, 0, 200, 200));
            painter.end();
            return img.pixelColor(probe);
        };

        rect.brush_follows_stick = false;
        rect.img_angle = 0;
        const QColor flat_still = colour_at_probe(&rect);
        rect.img_angle = 90;
        const QColor turned_still = colour_at_probe(&rect);
        // il punto è coperto in entrambi i casi (altrimenti il test non misura nulla)...
        QVERIFY(flat_still != QColor(Qt::red));
        QVERIFY(turned_still != QColor(Qt::red));
        // ...e il gradiente è fermo nella scena: stesso punto, stesso colore
        QCOMPARE(turned_still, flat_still);

        // controprova: con l'ancoraggio allo stick lo stesso punto DEVE cambiare colore, sennò
        // il test sopra passerebbe anche per un gradiente diventato una tinta unita
        rect.brush_follows_stick = true;
        rect.img_angle = 0;
        const QColor flat_follow = colour_at_probe(&rect);
        rect.img_angle = 90;
        const QColor turned_follow = colour_at_probe(&rect);
        QVERIFY(qAbs(qGray(turned_follow.rgb()) - qGray(flat_follow.rgb())) > 20);
    }

    // Qt has no non-repeating brush style, so StickData::texture_tiled is enforced by clipping
    // the fill to the one instance the texture transform places. Rendered rather than asserted
    // on a matrix, because the whole point is what reaches the canvas: with tiling ON the fill
    // covers the shape, with it OFF only the tile-sized corner does — and the STROKE, which is
    // outside the clip, must survive either way.
    void NonTilingTextureFillPaintsOneInstanceOnly()
    {
        QImage tile(10, 10, QImage::Format_ARGB32);
        tile.fill(Qt::blue);

        StickData rect;
        rect.stick_type = StickData::RECT;
        rect.my_line = QLineF(100, 40, 100, 140);  // 100 di lunghezza, verso il basso
        rect.img_angle = 0;
        rect.img_w_scale = 60;                     // largo 60: molte ripetizioni di una tile da 10
        rect.brush = QBrush(tile);                 // scala 1 -> la tile resta 10x10
        rect.pen = QPen(Qt::black, 3);
        rect.brush_follows_stick = true;

        auto blue_pixels = [](StickData *data){
            QGraphicsScene render_scene;
            render_scene.setSceneRect(0, 0, 200, 200);
            render_scene.addItem(new StickGraphicsItem(data)); // la scena possiede la view
            QImage img(200, 200, QImage::Format_ARGB32);
            img.fill(Qt::white);
            QPainter painter(&img);
            render_scene.render(&painter, QRectF(0, 0, 200, 200), QRectF(0, 0, 200, 200));
            painter.end();
            int blue = 0, black = 0;
            for(int y = 0; y < img.height(); y++)
                for(int x = 0; x < img.width(); x++){
                    const QColor c = img.pixelColor(x, y);
                    if(c == QColor(Qt::blue)) blue++;
                    else if(c == QColor(Qt::black)) black++;
                }
            return QPair<int,int>(blue, black);
        };

        rect.texture_tiled = true;
        const QPair<int,int> tiled = blue_pixels(&rect);
        rect.texture_tiled = false;
        const QPair<int,int> single = blue_pixels(&rect);

        // ripetuta, la tile copre tutto il rettangolo (60 x 100, meno il bordo)
        QVERIFY(tiled.first > 4000);
        // una sola istanza: al massimo i 100 px della tile, e comunque qualcosa
        QVERIFY(single.first > 0);
        QVERIFY(single.first <= 100);
        // il contorno sta FUORI dal clip e sopravvive identico in entrambi i casi
        QVERIFY(tiled.second > 0);
        QCOMPARE(single.second, tiled.second);
    }

    // POLYGON sticks persist their normalized-local vertex list after the shared img
    // block; both the stream operators and Clone()/CopyFrom() must carry it
    void StickPolygonRoundTrip()
    {
        StickData source;
        source.stick_type = StickData::POLYGON;
        source.my_line = QLineF(10, 10, 10, 110);
        source.img_angle = 12.5f;
        source.img_angle_offset = 30;
        source.img_offset = QPointF(5, -3);
        source.polygon_points << QPointF(0.1, 0.2) << QPointF(-0.5, 0.75) << QPointF(0.33, -0.25);
        source.vertex_curvatures << 0.25f << 0.0f << 0.75f; // curvatura per vertice (POLYGON)

        QByteArray bytes;
        {
            QDataStream out(&bytes, QIODevice::WriteOnly);
            out << source;
        }
        StickData loaded;
        {
            QDataStream in(&bytes, QIODevice::ReadOnly);
            in >> loaded;
        }
        QCOMPARE(loaded.stick_type, source.stick_type);
        QCOMPARE(loaded.img_angle, source.img_angle);
        QCOMPARE(loaded.img_angle_offset, source.img_angle_offset);
        QCOMPARE(loaded.img_offset, source.img_offset);
        QCOMPARE(loaded.polygon_points, source.polygon_points);
        QCOMPARE(loaded.vertex_curvatures, source.vertex_curvatures);

        StickData *clone = source.Clone();
        QCOMPARE(clone->polygon_points, source.polygon_points);
        delete clone;

        // PolygonTransform() must be a bijection between stored vertices and the scene
        QTransform t = source.PolygonTransform();
        for (const QPointF &pt : source.polygon_points) {
            QPointF back = t.inverted().map(t.map(pt));
            QVERIFY(qAbs(back.x() - pt.x()) < 1e-9);
            QVERIFY(qAbs(back.y() - pt.y()) < 1e-9);
        }
    }

    // MULTILINE persists interior vertices plus the parallel per-vertex width and
    // curvature lists (virtual indexing: interior count + the two endpoints)
    void StickMultilineRoundTrip()
    {
        StickData source;
        source.stick_type = StickData::MULTILINE;
        source.my_line = QLineF(0, 0, 0, 100);
        source.img_angle = 0;
        source.polygon_points << QPointF(0.2, 0.3) << QPointF(-0.1, 0.6);
        source.vertex_widths << 6.0f << 8.0f << 10.0f << 4.0f;
        source.vertex_curvatures << 0.0f << 0.5f << 1.0f << 0.0f;
        source.pen.setWidthF(6.0);

        QByteArray bytes;
        {
            QDataStream out(&bytes, QIODevice::WriteOnly);
            out << source;
        }
        StickData loaded;
        {
            QDataStream in(&bytes, QIODevice::ReadOnly);
            in >> loaded;
        }
        QCOMPARE(loaded.stick_type, source.stick_type);
        QCOMPARE(loaded.polygon_points, source.polygon_points);
        QCOMPARE(loaded.vertex_widths, source.vertex_widths);
        QCOMPARE(loaded.vertex_curvatures, source.vertex_curvatures);

        StickData *clone = source.Clone();
        QCOMPARE(clone->polygon_points, source.polygon_points);
        QCOMPARE(clone->vertex_widths, source.vertex_widths);
        QCOMPARE(clone->vertex_curvatures, source.vertex_curvatures);
        delete clone;
    }

    // figure-level round trip on pure data: scratch objects need no scene and no flags
    void StickFigureDataRoundTrip()
    {
        StickFigureData source;
        source.name = "figura";
        StickData *master = new StickData();
        master->my_line = QLineF(0, 0, 0, 100);
        source.stick_list << master;
        source.master_stick = master;
        StickData *child = new StickData();
        child->my_line = QLineF(0, 100, 50, 100);
        child->parent = master;
        master->children << child;
        source.stick_list << child;
        StickData *step_child = new StickData();
        step_child->my_line = QLineF(0, 0, -50, 0);
        step_child->parent = master;
        step_child->stepchild = true;
        master->children << step_child;
        source.stick_list << step_child;
        source.current_stick = child;

        QByteArray bytes;
        {
            QDataStream out(&bytes, QIODevice::WriteOnly);
            out << source;
        }
        StickFigureData loaded;
        {
            QDataStream in(&bytes, QIODevice::ReadOnly);
            in >> loaded;
        }

        QCOMPARE(loaded.stick_list.count(), 3);
        QCOMPARE(loaded.name, source.name);
        QCOMPARE(loaded.master_stick, loaded.stick_list[0]);
        QCOMPARE(loaded.current_stick, loaded.stick_list[1]); // regression: used to always reset to stick_list[0]
        QVERIFY(loaded.stick_list[0]->parent == nullptr);
        QCOMPARE(loaded.stick_list[1]->parent, loaded.stick_list[0]);
        QCOMPARE(loaded.stick_list[2]->parent, loaded.stick_list[0]);
        QVERIFY(loaded.stick_list[2]->stepchild);
        QVERIFY(!loaded.stick_list[1]->stepchild);
        QVERIFY(loaded.stick_list[0]->children.contains(loaded.stick_list[1]));
        QVERIFY(loaded.stick_list[0]->children.contains(loaded.stick_list[2]));
        for (int i = 0; i < 3; i++)
            QCOMPARE(loaded.stick_list[i]->my_line, source.stick_list[i]->my_line);
        // the destructors free the sticks — no scratch-cleanup choreography left
    }

    void DataCloneIsIndependent()
    {
        StickFigureData source;
        StickData *master = new StickData();
        master->my_line = QLineF(0, 0, 0, 100);
        source.stick_list << master;
        source.master_stick = master;
        StickData *child = new StickData();
        child->my_line = QLineF(0, 100, 50, 100);
        child->parent = master;
        master->children << child;
        source.stick_list << child;

        StickFigureData *copy = source.Clone();
        QCOMPARE(copy->stick_list.count(), 2);
        QVERIFY(copy->stick_list[0] != source.stick_list[0]);
        QCOMPARE(copy->master_stick, copy->stick_list[0]);
        QCOMPARE(copy->stick_list[1]->parent, copy->stick_list[0]);
        QVERIFY(copy->stick_list[0]->children.contains(copy->stick_list[1]));

        QLineF original_line = source.stick_list[0]->my_line;
        copy->stick_list[0]->my_line.translate(5, 5);
        QCOMPARE(source.stick_list[0]->my_line, original_line);
        delete copy;
    }

    // Phase 6: DataCloneIsIndependent above only exercises LINE sticks (no images) —
    // this covers the deep-image-copy path of StickData::CopyFrom() through the
    // StickFigureData::Clone() wrapper, pure data, no scene/view involved
    void StickFigureDataCloneDeepCopiesImages()
    {
        StickFigureData source;
        StickData *imgStick = new StickData();
        imgStick->stick_type = StickData::IMAGE;
        imgStick->my_line = QLineF(0, 0, 0, 50);
        QImage *img = new QImage(4, 4, QImage::Format_ARGB32);
        img->fill(Qt::red);
        imgStick->stick_img_list << img;
        imgStick->stick_img = img;
        source.stick_list << imgStick;
        source.master_stick = imgStick;

        StickFigureData *copy = source.Clone();
        QCOMPARE(copy->stick_list.count(), 1);
        QCOMPARE(copy->stick_list[0]->stick_img_list.count(), 1);
        QVERIFY(copy->stick_list[0]->stick_img != source.stick_list[0]->stick_img); // deep copy, not a shared pointer
        QCOMPARE(*copy->stick_list[0]->stick_img, *source.stick_list[0]->stick_img); // same pixels

        // mutating the clone's image must not affect the source's
        copy->stick_list[0]->stick_img->fill(Qt::blue);
        QCOMPARE(source.stick_list[0]->stick_img->pixelColor(0, 0), QColor(Qt::red));

        delete copy;
    }

    // Phase 6: FrameData::Clone() remaps total_sticks and current_stick_figure onto the
    // cloned figures by index — this is easy to get wrong (stale pointers into the
    // source) and had no direct pure-data test before
    void FrameDataCloneRemapsReferences()
    {
        FrameData source;
        source.frame_number = 3;
        source.num_of_items = 2;

        StickFigureData *figureA = new StickFigureData();
        StickData *stickA = new StickData();
        stickA->my_line = QLineF(0, 0, 0, 50);
        figureA->stick_list << stickA;
        figureA->master_stick = stickA;
        figureA->current_stick = stickA;
        source.stick_figures << figureA;

        StickFigureData *figureB = new StickFigureData();
        StickData *stickB = new StickData();
        stickB->my_line = QLineF(0, 50, 0, 100);
        figureB->stick_list << stickB;
        figureB->master_stick = stickB;
        source.stick_figures << figureB;

        // deliberately out of figure order, to prove the remap is index-based, not positional
        source.total_sticks << stickB << stickA;
        source.current_stick_figure = figureA;

        FrameData *copy = source.Clone();
        QCOMPARE(copy->stick_figures.count(), 2);
        QVERIFY(copy->stick_figures[0] != figureA);
        QCOMPARE(copy->total_sticks.count(), 2);
        QCOMPARE(copy->total_sticks[0], copy->stick_figures[1]->stick_list[0]); // was stickB
        QCOMPARE(copy->total_sticks[1], copy->stick_figures[0]->stick_list[0]); // was stickA
        QCOMPARE(copy->current_stick_figure, copy->stick_figures[0]);

        QLineF original_line = stickA->my_line;
        copy->stick_figures[0]->stick_list[0]->my_line.translate(10, 10);
        QCOMPARE(stickA->my_line, original_line);

        delete copy;
    }

    // Phase 6: FrameData's operator>> rebuilds total_sticks from each stick's `order`
    // field, not from insertion/figure order (see framedata.cpp) — this is the one
    // reordering behavior FrameSnapshotRoundTrip (which uses sequential orders via a
    // live frame) never actually exercises
    void FrameDataRoundTrip()
    {
        FrameData source;
        source.frame_number = 5;
        source.num_of_items = 2;

        StickFigureData *figureA = new StickFigureData();
        StickData *stickA = new StickData();
        stickA->my_line = QLineF(0, 0, 0, 50);
        stickA->order = 1; // second in z-order despite being the first figure added
        figureA->stick_list << stickA;
        figureA->master_stick = stickA;
        figureA->current_stick = stickA;
        source.stick_figures << figureA;

        StickFigureData *figureB = new StickFigureData();
        StickData *stickB = new StickData();
        stickB->my_line = QLineF(0, 50, 0, 100);
        stickB->order = 0; // first in z-order despite being the second figure added
        figureB->stick_list << stickB;
        figureB->master_stick = stickB;
        source.stick_figures << figureB;

        source.current_stick_figure = figureA;

        QByteArray bytes;
        {
            QDataStream out(&bytes, QIODevice::WriteOnly);
            out << source;
        }
        FrameData loaded;
        {
            QDataStream in(&bytes, QIODevice::ReadOnly);
            in >> loaded;
        }

        QCOMPARE(loaded.stick_figures.count(), 2);
        QCOMPARE(loaded.frame_number, source.frame_number);
        QCOMPARE(loaded.num_of_items, source.num_of_items);
        QCOMPARE(loaded.total_sticks.count(), 2);
        QCOMPARE(loaded.total_sticks[0]->my_line, stickB->my_line); // order 0
        QCOMPARE(loaded.total_sticks[1]->my_line, stickA->my_line); // order 1
        QVERIFY(loaded.current_stick_figure != nullptr);
        QCOMPARE(loaded.current_stick_figure->current_stick->my_line, stickA->my_line);
    }

    void CopyPasteStickFigure()
    {
        AddFrame();
        DrawStick(QPointF(100, 100), QPointF(100, 200));
        DrawStick(QPointF(100, 200), QPointF(150, 250));
        StickFigure *source = CurrentStickFigure();
        QCOMPARE(source->stick_list.count(), 2);

        // replicates Widget::on_copyStickFigureBtn_clicked() (widget.cpp)
        delete view->copy_stick_figure_buffer;
        view->copy_stick_figure_buffer = ExtractStickFigureData(*source);

        StickFigureData *buffered = view->copy_stick_figure_buffer;
        QCOMPARE(buffered->stick_list.count(), 2);
        QCOMPARE(buffered->stick_list[0]->my_line, source->stick_list[0]->my_line);
        QCOMPARE(buffered->stick_list[1]->my_line, source->stick_list[1]->my_line);
        QCOMPARE(buffered->stick_list[1]->parent, buffered->stick_list[0]);
        QCOMPARE(buffered->master_stick, buffered->stick_list[0]);
        QCOMPARE(buffered->current_stick, buffered->stick_list[1]); // last-drawn stick is current

        // deep copy: mutating the buffer leaves the source untouched
        QLineF source_line = source->stick_list[0]->my_line;
        buffered->stick_list[0]->my_line.translate(5, 5);
        QCOMPARE(source->stick_list[0]->my_line, source_line);
        buffered->stick_list[0]->my_line.translate(-5, -5);

        // replicates Widget::on_pasteStickFigureBtn_clicked() (widget.cpp)
        view->StoreUndo(CMD_SIMPLE);
        StickFigure *pasted = AddStick();
        PopulateLiveStickFigure(pasted, *buffered, true, true);
        pasted->Refresh(0);
        for (StickData *s : pasted->stick_list)
            CurrentFrame()->total_sticks.append(s);
        view->AddHandles(pasted);

        QCOMPARE(pasted->stick_list.count(), 2);
        QCOMPARE(pasted->stick_list[1]->parent, pasted->stick_list[0]);
        // regression: PopulateLiveStickFigure used to always reset current_stick to
        // stick_list[0], discarding what ExtractStickFigureData had just captured
        QCOMPARE(pasted->current_stick, pasted->stick_list[1]);
        // pasted sticks really live on the scene (attach_to_scene = true)
        QCOMPARE(pasted->stick_list[0]->view->scene(), scene);
    }

    // deleting the on-screen IMAGE stick (its view detached, its image freed by ~StickData)
    // after an undo snapshot has cloned it: the snapshot keeps its own copy
    void DeleteLiveImageStick()
    {
        AddFrame();
        StickData *drawn = DrawStick(QPointF(500, 100), QPointF(500, 200));
        // upgrade to IMAGE like DrawCmd's DRAWIMG branch (myview.cpp)
        drawn->stick_type = StickData::IMAGE;
        QImage image(8, 8, QImage::Format_ARGB32);
        image.fill(Qt::green);
        drawn->SetSingleImage(image, "img");

        view->StoreUndo(CMD_SIMPLE);

        // live deletion via the delete-key flow (MyView::keyPressEvent())
        StickFigure *figure = CurrentStickFigure();
        int idx = figure->stick_list.indexOf(drawn);
        CurrentFrame()->total_sticks.removeAll(drawn);
        figure->DeleteStick(idx);
        figure->current_stick = nullptr; // the key handler moves selection to the parent (none here)
        QCOMPARE(figure->stick_list.count(), 0);
    }

    // the exact snapshot StoreUndo() takes since Phase 2b (plain data extraction),
    // plus the FrameData byte round-trip the file paths use
    void FrameSnapshotRoundTrip()
    {
        AddFrame();
        DrawStick(QPointF(10, 10), QPointF(10, 110));
        DrawStick(QPointF(10, 110), QPointF(60, 160));
        Frame *live_frame = CurrentFrame();
        view->UpdateFrameOrder(live_frame); // StoreUndo() does this before snapshotting

        FrameData *snapshot = ExtractFrameData(*live_frame);
        QCOMPARE(snapshot->stick_figures.count(), live_frame->stick_figures.count());
        QCOMPARE(snapshot->frame_number, live_frame->frame_number);
        QCOMPARE(snapshot->num_of_items, live_frame->num_of_items);
        QCOMPARE(snapshot->total_sticks.count(), live_frame->total_sticks.count());
        for (int i = 0; i < live_frame->stick_figures.count(); i++) {
            StickFigure *live_figure = live_frame->stick_figures[i];
            StickFigureData *snapshot_figure = snapshot->stick_figures[i];
            QCOMPARE(snapshot_figure->stick_list.count(), live_figure->stick_list.count());
            for (int j = 0; j < live_figure->stick_list.count(); j++)
                QCOMPARE(snapshot_figure->stick_list[j]->my_line, live_figure->stick_list[j]->my_line);
        }

        // byte round-trip: same layout as the pre-refactor shared operators
        QByteArray bytes;
        {
            QDataStream out(&bytes, QIODevice::WriteOnly);
            out << *snapshot;
        }
        FrameData loaded;
        {
            QDataStream in(&bytes, QIODevice::ReadOnly);
            in >> loaded;
        }
        QCOMPARE(loaded.stick_figures.count(), snapshot->stick_figures.count());
        QCOMPARE(loaded.frame_number, snapshot->frame_number);
        QCOMPARE(loaded.num_of_items, snapshot->num_of_items);
        QCOMPARE(loaded.total_sticks.count(), snapshot->total_sticks.count());
        for (int j = 0; j < snapshot->total_sticks.count(); j++)
            QCOMPARE(loaded.total_sticks[j]->order, snapshot->total_sticks[j]->order);
        QVERIFY(loaded.current_stick_figure != nullptr);

        delete snapshot; // pure data: plain delete, no scratch choreography
    }

    void UndoSimpleEdit()
    {
        AddFrame();
        DrawStick(QPointF(100, 100), QPointF(100, 200));
        int figure_index = CurrentFrame()->stick_figures.indexOf(CurrentStickFigure());
        QLineF original_line = CurrentStickFigure()->stick_list[0]->my_line;

        // a "simple" edit: StoreUndo(CMD_SIMPLE) + direct model mutation
        view->StoreUndo(CMD_SIMPLE);
        CurrentStickFigure()->Traslate(10, 20);
        QLineF moved_line = CurrentStickFigure()->stick_list[0]->my_line;
        QVERIFY(moved_line != original_line);

        view->undo_stack->undo();
        QCOMPARE(CurrentFrame()->stick_figures[figure_index]->stick_list[0]->my_line, original_line);

        view->undo_stack->redo();
        QCOMPARE(CurrentFrame()->stick_figures[figure_index]->stick_list[0]->my_line, moved_line);
    }

    void UndoAddFrame()
    {
        int frames_before = view->my_animation->frame_list.count();
        int current_number_before = CurrentFrame()->frame_number;

        AddFrame();
        QCOMPARE(view->my_animation->frame_list.count(), frames_before + 1);

        view->undo_stack->undo();
        QCOMPARE(view->my_animation->frame_list.count(), frames_before);
        QCOMPARE(CurrentFrame()->frame_number, current_number_before);

        view->undo_stack->redo();
        QCOMPARE(view->my_animation->frame_list.count(), frames_before + 1);
    }

    // isolates the CMD_ADDFRAME+undo path specifically: RestoreFrameSnapshot() calls
    // Animation::DeleteFrame() on the added frame (~Frame -> delete each StickFigure ->
    // ~StickFigure()), which is a DIFFERENT code path from ClearFrame() (used on the frame
    // being restored INTO, not the one being removed). Built the image stick directly,
    // bypassing DrawStick()/StoreUndo(), so only ONE undo command (CMD_ADDFRAME) exists —
    // undoing it must delete the whole added frame, sticks included, in a single step.
    void UndoAddFrameFreesImageStick()
    {
        AddFrame();
        StickFigure *figure = CurrentStickFigure();
        StickData *img_stick = new StickData();
        img_stick->my_line = QLineF(700, 100, 700, 200);
        // attach the view WHILE the type is still LINE (default): the stick constructor calls
        // UpdateBr(0) at once — same order as MyView::DrawCmd() (myview.cpp)
        StickGraphicsItem *img_stick_view = FramePresenter::AttachView(img_stick, scene);
        img_stick_view->my_stick_figure = figure;
        img_stick->stick_type = StickData::IMAGE;
        QImage image(8, 8, QImage::Format_ARGB32);
        image.fill(Qt::blue);
        img_stick->SetSingleImage(image, "leak-check");
        figure->stick_list.append(img_stick);
        figure->master_stick = img_stick;
        figure->current_stick = img_stick;
        CurrentFrame()->total_sticks.append(img_stick);
        const int frames = view->my_animation->frame_list.count();

        view->undo_stack->undo(); // CMD_ADDFRAME+undo: deletes the frame img_stick lives in
        QCOMPARE(view->my_animation->frame_list.count(), frames - 1);
    }

    void UndoDeleteFrame()
    {
        AddFrame();
        DrawStick(QPointF(50, 50), QPointF(50, 150));
        int frames_before = view->my_animation->frame_list.count();
        int sticks_before = CurrentFrame()->total_sticks.count();
        int deleted_number = CurrentFrame()->frame_number;

        // replicates Widget::on_deleteFrameBtn_clicked() (widget.cpp:559)
        view->StoreUndo(CMD_DELETEFRAME);
        view->DeleteFrame(CurrentFrame());
        view->MoveToFrame(CurrentFrame());
        QCOMPARE(view->my_animation->frame_list.count(), frames_before - 1);

        view->undo_stack->undo();
        QCOMPARE(view->my_animation->frame_list.count(), frames_before);
        QCOMPARE(CurrentFrame()->frame_number, deleted_number);
        QCOMPARE(CurrentFrame()->total_sticks.count(), sticks_before);

        view->undo_stack->redo();
        QCOMPARE(view->my_animation->frame_list.count(), frames_before - 1);
    }

    void UndoMoveToFrame()
    {
        AddFrame();
        int origin_number = CurrentFrame()->frame_number;
        Frame *other_frame = view->my_animation->frame_list[0];
        QVERIFY(other_frame != CurrentFrame());

        // replicates Widget::on_frameListWidget_itemClicked() (widget.cpp:568)
        view->StoreUndo(CMD_MOVETOFRAME);
        view->MoveToFrame(other_frame);
        QCOMPARE(CurrentFrame()->frame_number, 0);

        view->undo_stack->undo();
        QCOMPARE(CurrentFrame()->frame_number, origin_number);
    }

    // MyView::GenerateInbetweens(): N frames appear between the two keyframes with every
    // stick at its linearly interpolated pose, the keyframes themselves are untouched, and
    // the whole batch is ONE undo step (FrameBatchUndoCommand, myview.cpp).
    void GenerateInbetweensInterpolatesAndIsOneUndoStep()
    {
        AddFrame();
        StickData *start_stick = DrawStick(QPointF(100, 100), QPointF(100, 200));
        Frame *start_frame = CurrentFrame();
        AddFrame(); // secondo keyframe: stessa struttura (1 figura, 1 stick), posa diversa
        StickData *end_stick = DrawStick(QPointF(200, 100), QPointF(200, 300));
        // un riempimento a gradiente su entrambi i keyframe: non ha punto intermedio
        // lineare, quindi InterpolateStickData() deve LASCIARLO STARE invece di appiattirlo
        // a tinta unita (QPen::setColor rimpiazzerebbe il brush del pen — vedi IsSolidFill())
        QLinearGradient gradient(0, 0, 1, 1);
        gradient.setColorAt(0, Qt::red);
        gradient.setColorAt(1, Qt::blue);
        start_stick->brush = QBrush(gradient);
        end_stick->brush = QBrush(gradient);
        start_stick->pen.setBrush(QBrush(gradient));
        end_stick->pen.setBrush(QBrush(gradient));
        int start_index = start_frame->frame_number;
        QCOMPARE(view->my_animation->frame_list[start_index + 1], CurrentFrame()); // adiacenti
        int frames_before = view->my_animation->frame_list.count();

        QCOMPARE(view->GenerateInbetweens(start_index, 3), QString()); // nessun rifiuto
        QCOMPARE(view->my_animation->frame_list.count(), frames_before + 3);

        // il secondo dei tre frame generati sta a t = 2/4, cioè esattamente a metà strada
        Frame *middle = view->my_animation->frame_list[start_index + 2];
        StickData *middle_stick = middle->stick_figures[0]->stick_list[0];
        QCOMPARE(middle_stick->my_line, QLineF(150, 100, 150, 250));
        QCOMPARE(middle->frame_number, start_index + 2);
        // il gradiente è sopravvissuto all'interpolazione, su entrambi i lati
        QCOMPARE(middle_stick->brush.style(), Qt::LinearGradientPattern);
        QCOMPARE(middle_stick->pen.brush().style(), Qt::LinearGradientPattern);
        // i due keyframe restano intatti
        QCOMPARE(start_stick->my_line, QLineF(100, 100, 100, 200));
        QCOMPARE(end_stick->my_line, QLineF(200, 100, 200, 300));

        view->undo_stack->undo(); // un solo passo deve togliere tutti e tre
        QCOMPARE(view->my_animation->frame_list.count(), frames_before);
        QCOMPARE(CurrentFrame()->frame_number, start_index);
        view->undo_stack->redo();
        QCOMPARE(view->my_animation->frame_list.count(), frames_before + 3);
        QCOMPARE(view->my_animation->frame_list[start_index + 2]
                 ->stick_figures[0]->stick_list[0]->my_line, QLineF(150, 100, 150, 250));

        // i test slot condividono una sola animazione e i successivi danno per scontato che
        // AddFrame() aggiunga in coda (cioè che il frame corrente sia l'ultimo): qui il
        // corrente è un frame generato, che di frame dopo di sé ne ha ancora
        view->MoveToFrame(view->my_animation->frame_list.last());
    }

    // structural mismatch between the two keyframes: nothing is generated and the reason
    // comes back as text (Widget::on_generateInbetweenBtn_clicked() shows it)
    void GenerateInbetweensRefusesMismatchedFrames()
    {
        AddFrame();
        DrawStick(QPointF(10, 10), QPointF(10, 60));
        Frame *start_frame = CurrentFrame();
        AddFrame();
        DrawStick(QPointF(20, 10), QPointF(20, 60));
        DrawStick(QPointF(20, 60), QPointF(60, 60)); // un secondo stick: 1 contro 2
        int frames_before = view->my_animation->frame_list.count();

        QVERIFY(!view->GenerateInbetweens(start_frame->frame_number, 2).isEmpty());
        QCOMPARE(view->my_animation->frame_list.count(), frames_before); // niente è cambiato
        // e nemmeno un frame inesistente oltre l'ultimo
        QVERIFY(!view->GenerateInbetweens(view->my_animation->frame_list.count() - 1, 1).isEmpty());
        QCOMPARE(view->my_animation->frame_list.count(), frames_before);
    }

    // MyView::InsertFrames()/DeleteFrames(): a contiguous BLOCK of frames enters or leaves
    // in ONE undo step (FrameBatchUndoCommand, myview.cpp), in its original order, and the
    // snapshots belong to the undo entry (so a paste can be repeated from the same buffer).
    // Replicates what Widget::on_cpyFrame_clicked()/on_pasteFrame_clicked() and
    // on_deleteFrameBtn_clicked() do for a multi-frame selection in the frame list.
    void MultiFramePasteAndDeleteAreOneUndoStep()
    {
        AddFrame();
        DrawStick(QPointF(30, 30), QPointF(30, 80));
        int first_index = CurrentFrame()->frame_number;
        AddFrame();
        DrawStick(QPointF(40, 30), QPointF(40, 90));
        int frames_before = view->my_animation->frame_list.count();

        // "copia i due frame selezionati" (on_cpyFrame_clicked): il buffer è puro dato
        QList<FrameData *> copy_buffer;
        copy_buffer.append(ExtractFrameData(*view->my_animation->frame_list[first_index]));
        copy_buffer.append(ExtractFrameData(*view->my_animation->frame_list[first_index + 1]));
        // "incolla" dopo il frame corrente: all'undo stack vanno dei Clone(), il buffer resta
        QList<FrameData *> snapshots;
        for (FrameData *copied : copy_buffer)
            snapshots.append(copied->Clone());
        int paste_at = CurrentFrame()->frame_number + 1;
        view->InsertFrames(paste_at, snapshots);

        QCOMPARE(view->my_animation->frame_list.count(), frames_before + 2);
        // ordine originale conservato, e ogni frame incollato è numerato per la sua posizione
        QCOMPARE(view->my_animation->frame_list[paste_at]->frame_number, paste_at);
        QCOMPARE(view->my_animation->frame_list[paste_at + 1]->frame_number, paste_at + 1);
        QCOMPARE(view->my_animation->frame_list[paste_at]->stick_figures[0]->stick_list[0]->my_line,
                 QLineF(30, 30, 30, 80));
        QCOMPARE(view->my_animation->frame_list[paste_at + 1]->stick_figures[0]->stick_list[0]->my_line,
                 QLineF(40, 30, 40, 90));

        view->undo_stack->undo(); // un solo passo deve togliere entrambi
        QCOMPARE(view->my_animation->frame_list.count(), frames_before);
        view->undo_stack->redo();
        QCOMPARE(view->my_animation->frame_list.count(), frames_before + 2);

        // la sequenza che segfaultava: LASCIARE il blocco (le righe della lista layer del
        // primo frame incollato muoiono lì, in MoveToFrame) e solo POI annullare. Il ciclo
        // di cancellazione passava ad Animation::DeleteFrame() un QListWidgetItem già
        // distrutto, perché è DeleteFrame stessa a riassegnare current_frame a ogni giro —
        // vedi MyView::ClearLayerRows(). Serve un blocco IN CODA: il current riassegnato
        // ricade sull'ultimo frame rimasto, cioè sul prossimo che il ciclo cancella
        view->MoveToFrame(view->my_animation->frame_list[0]);
        view->undo_stack->undo();
        QCOMPARE(view->my_animation->frame_list.count(), frames_before);
        view->undo_stack->redo();
        QCOMPARE(view->my_animation->frame_list.count(), frames_before + 2);

        // ...e ora cancellali insieme, che è l'altra direzione dello stesso comando
        QVERIFY(view->DeleteFrames(paste_at, 2));
        QCOMPARE(view->my_animation->frame_list.count(), frames_before);
        view->undo_stack->undo();
        QCOMPARE(view->my_animation->frame_list.count(), frames_before + 2);
        QCOMPARE(view->my_animation->frame_list[paste_at]->stick_figures[0]->stick_list[0]->my_line,
                 QLineF(30, 30, 30, 80));
        view->undo_stack->redo();
        QCOMPARE(view->my_animation->frame_list.count(), frames_before);
        // un blocco che comprende TUTTI i frame è rifiutato senza toccare niente:
        // un'animazione ha sempre almeno un frame
        QVERIFY(!view->DeleteFrames(0, view->my_animation->frame_list.count()));
        QCOMPARE(view->my_animation->frame_list.count(), frames_before);

        qDeleteAll(copy_buffer);
        // i test successivi danno per scontato che il frame corrente sia l'ultimo
        view->MoveToFrame(view->my_animation->frame_list.last());
    }

    // MoveToFrame(): a frame switch leaves EXACTLY the new frame selected in the frame list.
    // The list is ContiguousSelection in the app (Widget's ctor — the test binary doesn't link
    // widget.cpp, hence the guard below), and in any mode other than SingleSelection
    // QListWidgetItem::setSelected() does NOT clear the previous selection, so every switch
    // used to leave the frame it came from selected too (most obvious when duplicating a frame).
    void MoveToFrameSelectsOnlyTheNewFrame()
    {
        // ripristina la modalità da un DISTRUTTORE: un QVERIFY che fallisce esce subito, e
        // lasciarla cambiata falserebbe gli slot successivi (stessa ragione del guard in
        // ApplyingAGradientEnablesTheStyleCheckBoxes)
        struct Restore {
            QListWidget *list;
            QAbstractItemView::SelectionMode previous;
            ~Restore() { list->setSelectionMode(previous); }
        } restore{my_frame_widget_list, my_frame_widget_list->selectionMode()};
        my_frame_widget_list->setSelectionMode(QAbstractItemView::ContiguousSelection);

        AddFrame();
        QCOMPARE(my_frame_widget_list->selectedItems().count(), 1);
        AddFrame(); // il frame lasciato non deve restare selezionato accanto al nuovo
        QCOMPARE(my_frame_widget_list->selectedItems().count(), 1);
        QCOMPARE(my_frame_widget_list->selectedItems().first(), CurrentFrame()->linked_item);
        QCOMPARE(my_frame_widget_list->currentItem(), CurrentFrame()->linked_item);
    }

    void ChopAndWeld()
    {
        AddFrame();
        StickFigure *figure = CurrentStickFigure();
        StickData *drawn = DrawStick(QPointF(100, 100), QPointF(100, 200));
        QCOMPARE(figure->stick_list.count(), 1);

        // replicates Widget::on_splitStick_clicked() (widget.cpp:1198)
        view->StoreUndo();
        view->RemoveHandles(figure);
        StickData *added = figure->Chop(figure->current_stick);
        view->AddHandles(figure);
        CurrentFrame()->total_sticks.append(added);

        QCOMPARE(figure->stick_list.count(), 2);
        QCOMPARE(drawn->my_line.p2(), QPointF(100, 150));
        QCOMPARE(added->my_line.p1(), QPointF(100, 150));
        QCOMPARE(added->my_line.p2(), QPointF(100, 200));
        QCOMPARE(added->parent, drawn);

        // replicates Widget::on_joinStick_clicked() (widget.cpp:1186), welding from the master
        figure->current_stick = drawn;
        view->StoreUndo();
        QList<StickData *> welded = figure->Weld(drawn);
        for (StickData *s : welded)
            CurrentFrame()->total_sticks.removeAll(s);

        QCOMPARE(figure->stick_list.count(), 1);
        QCOMPARE(drawn->my_line.p2(), QPointF(100, 200));
    }

    // "Copy sticks"/"Paste sticks" (MyView::CopyStickBranch()/PasteStickBranch()): the copy
    // takes the selected stick and its descendants and pushes no undo step; the paste hangs a
    // copy from the selected stick (root P1 on its P2) as ONE undo step and can be repeated. A
    // copied master leaves out its stepchildren (hung from its P1) and their chains.
    void CopyPasteStickBranch()
    {
        AddFrame();
        StickFigure *figure = CurrentStickFigure();
        StickData *master = DrawStick(QPointF(100, 100), QPointF(100, 200));
        StickData *arm = DrawStick(QPointF(100, 200), QPointF(150, 250));
        StickData *hand = DrawStick(QPointF(150, 250), QPointF(180, 260));
        StickData *step = DrawStick(QPointF(100, 100), QPointF(60, 60)); // from the master's P1
        StickData *step_child = DrawStick(QPointF(60, 60), QPointF(40, 40));
        QCOMPARE(hand->parent, arm);
        QVERIFY(step->stepchild);
        QCOMPARE(step_child->parent, step);
        delete view->stick_copy_buffer;
        view->stick_copy_buffer = nullptr;
        view->ClearUndo();

        // refusals change nothing
        QVERIFY(!view->PasteStickBranch().isEmpty()); // nothing copied yet
        CurrentFrame()->CurrentStickFigure() = nullptr;
        QVERIFY(!view->CopyStickBranch().isEmpty()); // no stick selected
        QVERIFY(view->stick_copy_buffer == nullptr);
        QCOMPARE(view->undo_stack->count(), 0);

        // copy the arm: arm + hand, no undo step
        view->my_animation->UpdateSelection(arm);
        QVERIFY(view->CopyStickBranch().isEmpty());
        QCOMPARE(view->undo_stack->count(), 0);
        QCOMPARE(view->stick_copy_buffer->stick_list.count(), 2);
        QVERIFY(view->stick_copy_buffer->master_stick->parent == nullptr);

        // paste under the hand: shifted by hand.P2 - arm.P1 = (80, 60)
        view->my_animation->UpdateSelection(hand);
        QVERIFY(view->PasteStickBranch().isEmpty());
        QCOMPARE(view->undo_stack->count(), 1);
        QCOMPARE(figure->stick_list.count(), 7);
        StickData *arm2 = figure->stick_list[5];
        StickData *hand2 = figure->stick_list[6];
        QCOMPARE(arm2->my_line, QLineF(180, 260, 230, 310));
        QCOMPARE(hand2->my_line, QLineF(230, 310, 260, 320));
        QCOMPARE(arm2->parent, hand);
        QCOMPARE(hand2->parent, arm2);
        QVERIFY(arm2->view != nullptr && hand2->view != nullptr);
        for (StickData *ancestor : {hand, arm, master})
            QVERIFY(ancestor->children.contains(arm2) && ancestor->children.contains(hand2));
        QVERIFY(CurrentFrame()->total_sticks.contains(arm2) && CurrentFrame()->total_sticks.contains(hand2));
        QCOMPARE(figure->current_stick, arm2); // the paste selects the pasted root

        // paste again, under the pasted root itself
        QVERIFY(view->PasteStickBranch().isEmpty());
        QCOMPARE(figure->stick_list.count(), 9);
        QCOMPARE(figure->stick_list[7]->parent, arm2);

        // copying the master takes its own chain (master, arm, hand and the 4 pasted sticks),
        // not the stepchild nor the stick hanging from it
        view->my_animation->UpdateSelection(master);
        QVERIFY(view->CopyStickBranch().isEmpty());
        QCOMPARE(view->stick_copy_buffer->stick_list.count(), 7);
        for (StickData *s : view->stick_copy_buffer->stick_list)
            QVERIFY(!s->stepchild);
        view->my_animation->UpdateSelection(hand);
        QVERIFY(view->PasteStickBranch().isEmpty());
        QCOMPARE(figure->stick_list.count(), 16);
        StickData *master2 = figure->stick_list[9];
        QCOMPARE(master2->parent, hand);
        QCOMPARE(master2->my_line.p1(), hand->my_line.p2());
        QCOMPARE(master2->children.count(), 6);
        QCOMPARE(view->undo_stack->count(), 3);

        // each paste undoes on its own (the frame is rebuilt, so read it afresh)
        view->undo_stack->undo();
        QCOMPARE(CurrentFrame()->stick_figures.first()->stick_list.count(), 9);
        view->undo_stack->undo();
        view->undo_stack->undo();
        QCOMPARE(CurrentFrame()->stick_figures.first()->stick_list.count(), 5);
        QVERIFY(view->stick_copy_buffer != nullptr); // undo leaves the buffer alone
    }

    // "Paste sticks at origin" (MyView::PasteStickBranch(true)): the copy starts at the selected
    // stick's origin and hangs from its parent, beside it and on its side; on the master it
    // starts from the master's origin as a stepchild chain
    void PasteStickBranchAtOrigin()
    {
        AddFrame();
        StickFigure *figure = CurrentStickFigure();
        StickData *master = DrawStick(QPointF(100, 100), QPointF(100, 200));
        StickData *arm = DrawStick(QPointF(100, 200), QPointF(150, 250));
        StickData *hand = DrawStick(QPointF(150, 250), QPointF(180, 260));
        view->ClearUndo();
        view->my_animation->UpdateSelection(arm);
        QVERIFY(view->CopyStickBranch().isEmpty()); // arm + hand

        // at the hand's origin: beside the hand, hanging from the arm
        view->my_animation->UpdateSelection(hand);
        QVERIFY(view->PasteStickBranch(true).isEmpty());
        QCOMPARE(figure->stick_list.count(), 5);
        StickData *arm2 = figure->stick_list[3];
        StickData *hand2 = figure->stick_list[4];
        QCOMPARE(arm2->parent, arm);
        QCOMPARE(arm2->my_line, QLineF(150, 250, 200, 300));
        QCOMPARE(hand2->parent, arm2);
        QVERIFY(!arm2->stepchild && !hand2->stepchild);
        QVERIFY(!hand->children.contains(arm2));
        for (StickData *ancestor : {arm, master})
            QVERIFY(ancestor->children.contains(arm2) && ancestor->children.contains(hand2));

        // at the master's origin: hanging from the master, as a stepchild chain
        view->my_animation->UpdateSelection(master);
        QVERIFY(view->PasteStickBranch(true).isEmpty());
        QCOMPARE(figure->stick_list.count(), 7);
        StickData *arm3 = figure->stick_list[5];
        StickData *hand3 = figure->stick_list[6];
        QCOMPARE(arm3->parent, master);
        QCOMPARE(arm3->my_line.p1(), master->my_line.p1());
        QCOMPARE(hand3->parent, arm3);
        QVERIFY(arm3->stepchild && hand3->stepchild);

        // at the origin of a stepchild hanging from the master: the master's origin again
        view->my_animation->UpdateSelection(arm3);
        QVERIFY(view->PasteStickBranch(true).isEmpty());
        StickData *arm4 = figure->stick_list[7];
        QCOMPARE(arm4->parent, master);
        QCOMPARE(arm4->my_line.p1(), master->my_line.p1());
        QVERIFY(arm4->stepchild && figure->stick_list[8]->stepchild);

        QCOMPARE(view->undo_stack->count(), 3);
        view->undo_stack->undo();
        QCOMPARE(CurrentFrame()->stick_figures.first()->stick_list.count(), 7);
    }

    // Pasting with no stick selected into an EMPTY current layer: either button pastes the branch
    // where it was copied, its root becoming the layer's master (a stepchild chain stops being
    // one). With no stick selected in a layer that is not empty, the paste is still refused.
    void PasteStickBranchIntoEmptyLayer()
    {
        AddFrame();
        DrawStick(QPointF(100, 100), QPointF(100, 200));
        StickData *step = DrawStick(QPointF(100, 100), QPointF(60, 60)); // from the master's P1
        StickData *step_child = DrawStick(QPointF(60, 60), QPointF(40, 40));
        QVERIFY(step->stepchild && step_child->stepchild);
        const QLineF step_line = step->my_line, step_child_line = step_child->my_line;
        view->my_animation->UpdateSelection(step);
        QVERIFY(view->CopyStickBranch().isEmpty()); // step + step_child

        for (bool at_origin : {false, true}) {
            StickFigure *empty = AddStick("empty");
            QVERIFY(empty->stick_list.isEmpty() && CurrentFrame()->CurrentStick() == nullptr);
            view->ClearUndo();
            QVERIFY(view->PasteStickBranch(at_origin).isEmpty());
            QCOMPARE(view->undo_stack->count(), 1);
            QCOMPARE(empty->stick_list.count(), 2);
            StickData *root = empty->stick_list[0];
            StickData *child = empty->stick_list[1];
            QCOMPARE(empty->master_stick, root);
            QVERIFY(root->parent == nullptr);
            QCOMPARE(child->parent, root);
            QVERIFY(root->children.contains(child));
            QVERIFY(!root->stepchild && !child->stepchild);
            QCOMPARE(root->my_line, step_line); // where it was copied
            QCOMPARE(child->my_line, step_child_line);
            QVERIFY(root->view != nullptr && CurrentFrame()->total_sticks.contains(child));
            QCOMPARE(CurrentFrame()->CurrentStickFigure(), empty);
            QCOMPARE(CurrentFrame()->CurrentStick(), root);
            view->undo_stack->undo();
            QVERIFY(CurrentFrame()->stick_figures.last()->stick_list.isEmpty());
        }

        // no stick selected, layer not empty: refused, nothing changes
        CurrentFrame()->CurrentStickFigure() = CurrentFrame()->stick_figures.first();
        CurrentFrame()->CurrentStick() = nullptr;
        view->ClearUndo();
        QVERIFY(!view->PasteStickBranch().isEmpty());
        QCOMPARE(view->undo_stack->count(), 0);
        QCOMPARE(CurrentFrame()->stick_figures.first()->stick_list.count(), 3);
    }

    void MergeTwoStickFigures()
    {
        AddFrame();
        StickFigure *main_figure = CurrentStickFigure();
        StickData *main_stick = DrawStick(QPointF(100, 100), QPointF(100, 200));
        StickFigure *to_join = AddStick("joined");
        StickData *join_master = DrawStick(QPointF(200, 200), QPointF(200, 300));
        QCOMPARE(CurrentStickFigure(), to_join);

        // replicates the JOIN branch of MyView::mousePressEvent() (myview.cpp:314)
        view->RemoveHandles(main_figure);
        MergeStickFigures(main_figure, main_stick, to_join);
        view->AddHandles(main_figure);

        QCOMPARE(main_figure->stick_list.count(), 3); // original + invisible linker + clone
        StickData *linker = main_figure->stick_list[1];
        StickData *joined_clone = main_figure->stick_list[2];
        QCOMPARE(linker->parent, main_stick);
        QCOMPARE(linker->pen.style(), Qt::NoPen);
        QCOMPARE(joined_clone->parent, linker);
        QCOMPARE(joined_clone->my_line, join_master->my_line);
        QCOMPARE(main_figure->master_stick, main_stick);
        QVERIFY(main_stick->children.contains(linker));
        QVERIFY(main_stick->children.contains(joined_clone));

        // the JOIN flow then deletes the merged-in layer via DeleteStickFigure()
        my_stick_figure_widget_list->clearSelection();
        to_join->linked_item->setSelected(true);
        view->DeleteStickFigure();
        for (StickData *s : CurrentStickFigure()->stick_list)
            if (!CurrentFrame()->total_sticks.contains(s))
                CurrentFrame()->total_sticks.append(s);
        QCOMPARE(CurrentFrame()->stick_figures.count(), 1);
        QCOMPARE(CurrentStickFigure(), main_figure);
    }

    void SplitStickFigure()
    {
        AddFrame();
        StickFigure *figure = CurrentStickFigure();
        StickData *master_stick = DrawStick(QPointF(100, 100), QPointF(100, 200));
        StickData *child_stick = DrawStick(QPointF(100, 200), QPointF(150, 250));
        QCOMPARE(child_stick->parent, master_stick);
        QCOMPARE(CurrentStickFigure()->current_stick, child_stick);
        int figures_before = CurrentFrame()->stick_figures.count();

        view->SplitStickFigure(); // replicates Widget::on_splitBtn_clicked() (widget.cpp:1180)

        QCOMPARE(CurrentFrame()->stick_figures.count(), figures_before + 1);
        StickFigure *branch = CurrentStickFigure();
        QVERIFY(branch != figure);
        QCOMPARE(branch->name, figure->name + "_split");
        QCOMPARE(branch->stick_list.count(), 1);
        QCOMPARE(figure->stick_list.count(), 1);
        QCOMPARE(branch->master_stick, branch->stick_list[0]);
        QCOMPARE(branch->stick_list[0]->my_line, QLineF(100, 200, 150, 250));
        QCOMPARE(figure->stick_list[0], master_stick);
    }

    void MergeThenSplitRemovesOrphanedLinker()
    {
        AddFrame();
        StickFigure *main_figure = CurrentStickFigure();
        StickData *main_stick = DrawStick(QPointF(100, 100), QPointF(100, 200));
        StickFigure *to_join = AddStick("joined");
        StickData *join_master = DrawStick(QPointF(200, 200), QPointF(200, 300));
        // il merge CLONA gli stick di to_join e DeleteStickFigure() libera gli originali:
        // join_master diventa dangling — la geometria va fotografata ORA (prima questo
        // confronto leggeva memoria liberata e passava per pura fortuna di heap)
        QLineF join_master_line = join_master->my_line;

        // replicates the JOIN branch of MyView::mousePressEvent() (myview.cpp:314)
        view->RemoveHandles(main_figure);
        MergeStickFigures(main_figure, main_stick, to_join);
        view->AddHandles(main_figure);
        my_stick_figure_widget_list->clearSelection();
        to_join->linked_item->setSelected(true);
        view->DeleteStickFigure();
        for (StickData *s : CurrentStickFigure()->stick_list)
            if (!CurrentFrame()->total_sticks.contains(s))
                CurrentFrame()->total_sticks.append(s);

        QCOMPARE(CurrentStickFigure(), main_figure);
        QCOMPARE(main_figure->stick_list.count(), 3); // main + invisible linker + joined clone
        StickData *linker = main_figure->stick_list[1];
        QVERIFY(linker->is_linker);
        StickData *joined_clone = main_figure->stick_list[2];

        // split the joined-in branch back off (replicates Widget::on_splitBtn_clicked())
        main_figure->current_stick = joined_clone;
        view->SplitStickFigure();

        // regression test: the now-childless linker must not survive the split, or its
        // endpoint handles get re-added to main_figure's scene forever by AddHandles() -
        // visually a "copy of the master handle" stuck on the now-disconnected figure
        QCOMPARE(main_figure->stick_list.count(), 1);
        QCOMPARE(main_figure->stick_list[0], main_stick);
        for (StickData *s : main_figure->stick_list)
            QVERIFY(!s->is_linker);

        StickFigure *branch = CurrentStickFigure();
        QVERIFY(branch != main_figure);
        QCOMPARE(branch->stick_list.count(), 1);
        QCOMPARE(branch->master_stick, branch->stick_list[0]);
        QCOMPARE(branch->stick_list[0]->my_line, join_master_line);
    }

    void SetMasterOnDirectChain()
    {
        AddFrame();
        StickFigure *figure = CurrentStickFigure();
        StickData *old_master = DrawStick(QPointF(200, 100), QPointF(200, 200));
        StickData *new_master = DrawStick(QPointF(200, 200), QPointF(200, 300));
        QCOMPARE(figure->master_stick, old_master);
        QCOMPARE(figure->current_stick, new_master);

        // replicates Widget::on_setMasterNodeBtn_clicked() (widget.cpp:1213)
        view->StoreUndo();
        figure->SetMaster(new_master);

        QCOMPARE(figure->master_stick, new_master);
        QVERIFY(new_master->parent == nullptr);
        QCOMPARE(old_master->parent, new_master);
        // the parent chain between old and new master is inverted (p1/p2 swapped)
        QCOMPARE(old_master->my_line, QLineF(200, 200, 200, 100));
        // the new master keeps its own direction
        QCOMPARE(new_master->my_line, QLineF(200, 200, 200, 300));
        QVERIFY(new_master->children.contains(old_master));
    }

    void AnimationFileRoundTrip()
    {
        AddFrame();
        DrawStick(QPointF(300, 100), QPointF(300, 200));
        QLineF drawn_line = CurrentStickFigure()->stick_list[0]->my_line;

        QList<int> figures_per_frame;
        QList<int> sticks_per_frame;
        for (Frame *f : view->my_animation->frame_list) {
            figures_per_frame << f->stick_figures.count();
            int sticks = 0;
            for (StickFigure *s : f->stick_figures)
                sticks += s->stick_list.count();
            sticks_per_frame << sticks;
        }
        int frame_count = view->my_animation->frame_list.count();
        // i nomi dei frame stanno nel trailer del formato v2 (Animation::operator<<)
        QString frame_name = "keyframe A";
        view->my_animation->frame_list[frame_count - 1]->name = frame_name;

        QString path = QDir::temp().filePath("sam_phase0_test.sam");
        view->my_animation->SaveAnimation(path);

        // replicates the load flow in mymainwindow.cpp: clear undo, load, land on frame 0
        view->ClearUndo();
        view->my_animation->LoadAnimation(path);
        QCOMPARE(view->my_animation->frame_list.count(), frame_count);
        view->MoveToFrame(view->my_animation->frame_list[0]);

        for (int i = 0; i < frame_count; i++) {
            Frame *f = view->my_animation->frame_list[i];
            QCOMPARE(f->stick_figures.count(), figures_per_frame[i]);
            int sticks = 0;
            for (StickFigure *s : f->stick_figures)
                sticks += s->stick_list.count();
            QCOMPARE(sticks, sticks_per_frame[i]);
        }
        Frame *last_frame = view->my_animation->frame_list[frame_count - 1];
        QCOMPARE(last_frame->stick_figures.last()->stick_list[0]->my_line, drawn_line);
        QCOMPARE(last_frame->name, frame_name);

        QFile::remove(path);
    }

    void LibraryRoundTrip()
    {
        AddFrame();
        DrawStick(QPointF(400, 100), QPointF(400, 200));
        StickFigure *source = CurrentStickFigure();
        source->name = "libfig";

        // replicates the add-to-library flow (myview.cpp:1386)
        QVERIFY(view->AddStickFigureToLibrary() != nullptr);
        QCOMPARE(stick_library_buffer->stick_figures.count(), 1);
        QCOMPARE(my_current_library_widget->count(), 1);

        // save + reload the library file: this is the path where a missing placeholder int
        // used to desync the whole byte stream (see Frame's operator<< libFlag comment)
        QString path = QDir::temp().filePath("sam_phase0_test.samlib");
        view->SaveLibrary(path);
        view->LoadLibrary(path);

        QCOMPARE(stick_library_buffer->stick_figures.count(), 1);
        StickFigureData *reloaded = stick_library_buffer->stick_figures[0];
        QCOMPARE(reloaded->name, QString("libfig"));
        QCOMPARE(reloaded->stick_list.count(), 1);
        QCOMPARE(reloaded->stick_list[0]->my_line, source->stick_list[0]->my_line);
        QCOMPARE(my_current_library_widget->count(), 1);

        // the widget entry carries the data record (what the add-to-scene handler casts)
        StickFigureData *from_item = qvariant_cast<StickFigureData*>(
            my_current_library_widget->item(0)->data(Qt::UserRole));
        QCOMPARE(from_item, reloaded);

        QFile::remove(path);
    }

    // ------------------------------------------------------------------------------------
    // Files saved by a NEWER build: every versioned record is refused, never misread.
    // A version above the supported one used to be taken for "the newest I know" and its extra
    // fields were read as the start of the next record, desyncing the stream. These pin that each
    // loader (stick record, .stck, .sam, .samlib) refuses it, says why through file_load_error,
    // and — the part that keeps the program alive — leaves what is open untouched.
    // ------------------------------------------------------------------------------------

    void NewerStickRecordVersionIsRefused()
    {
        StickData newer;
        newer.version = StickData::CURRENT_VERSION + 1;
        QByteArray bytes;
        { QDataStream out(&bytes, QIODevice::WriteOnly); out << newer; }

        file_load_error.clear();
        StickData loaded;
        QDataStream in(bytes);
        in >> loaded;
        QVERIFY(in.status() != QDataStream::Ok);
        QVERIFY(file_load_error.contains(QString::number(StickData::CURRENT_VERSION + 1)));
        QVERIFY(file_load_error.contains(QString::number(StickData::CURRENT_VERSION)));
        file_load_error.clear();

        // the newest version this build knows must still read (counterproof for an off-by-one)
        StickData current;
        QByteArray current_bytes;
        { QDataStream out(&current_bytes, QIODevice::WriteOnly); out << current; }
        QDataStream in_current(current_bytes);
        StickData loaded_current;
        in_current >> loaded_current;
        QCOMPARE(in_current.status(), QDataStream::Ok);
        QVERIFY(file_load_error.isEmpty());
    }

    void NewerStickFigureFileIsRefusedWithoutAnyLiveChange()
    {
        AddFrame();
        DrawStick(QPointF(120, 100), QPointF(120, 200));
        StickFigure *figure = CurrentStickFigure();
        const QString path = QDir::temp().filePath("sam_newer_figure.stck");

        figure->SaveStickFigure(path);
        StickFigureData *ok = LoadStickFigureData(path);
        QVERIFY(ok != nullptr);
        QVERIFY(file_load_error.isEmpty());
        delete ok;

        // the figure record itself newer
        figure->version = StickFigureData::CURRENT_VERSION + 1;
        figure->SaveStickFigure(path);
        figure->version = StickFigureData::CURRENT_VERSION;
        QVERIFY(LoadStickFigureData(path) == nullptr);
        QVERIFY(!file_load_error.isEmpty());

        // one of its STICKS newer, under a figure header that is fine
        figure->stick_list[0]->version = StickData::CURRENT_VERSION + 1;
        figure->SaveStickFigure(path);
        figure->stick_list[0]->version = StickData::CURRENT_VERSION;
        QVERIFY(LoadStickFigureData(path) == nullptr);
        QVERIFY(!file_load_error.isEmpty());

        // an unreadable path is a refusal too, not a crash
        QVERIFY(LoadStickFigureData(QDir::temp().filePath("sam_no_such_dir/x.stck")) == nullptr);
        QVERIFY(!file_load_error.isEmpty());

        // and a refusal must not poison the next, valid load
        figure->SaveStickFigure(path);
        StickFigureData *again = LoadStickFigureData(path);
        QVERIFY(again != nullptr);
        QVERIFY(file_load_error.isEmpty());
        delete again;
        QFile::remove(path);
    }

    void NewerAnimationFileIsRefusedAndTheOpenAnimationIsKept()
    {
        AddFrame();
        DrawStick(QPointF(200, 100), QPointF(200, 220));
        Animation *animation = view->my_animation;
        const QString path = QDir::temp().filePath("sam_newer_animation.sam");

        const QList<Frame*> frames_before = animation->frame_list;
        Frame *current_before = animation->current_frame;
        const int items_before = scene->items().count();
        const qint32 width_before = W;
        auto expect_untouched = [&]{
            QVERIFY(!file_load_error.isEmpty());
            QCOMPARE(animation->frame_list, frames_before);   // same Frame objects, not rebuilt
            QVERIFY(animation->current_frame == current_before);
            QCOMPARE(scene->items().count(), items_before);
            QCOMPARE(W, width_before);
            QCOMPARE(animation->version, Animation::CURRENT_VERSION);
        };

        // 1) the file's own header is newer
        animation->version = Animation::CURRENT_VERSION + 1;
        animation->SaveAnimation(path);
        animation->version = Animation::CURRENT_VERSION;
        QVERIFY(!animation->LoadAnimation(path));
        expect_untouched();

        // 2) the header is fine but one STICK record is newer — what a build that added a stick
        //    field without bumping the file header writes. Only discoverable mid-stream, i.e.
        //    after the point where ClearAnimation() used to have wiped the document.
        StickData *stick = CurrentStickFigure()->stick_list[0];
        stick->version = StickData::CURRENT_VERSION + 1;
        animation->SaveAnimation(path);
        stick->version = StickData::CURRENT_VERSION;
        QVERIFY(!animation->LoadAnimation(path));
        expect_untouched();

        // 3) not a file at all
        QVERIFY(!animation->LoadAnimation(QDir::temp().filePath("sam_no_such_dir/x.sam")));
        expect_untouched();

        // a refusal must not poison the next, valid load
        animation->SaveAnimation(path);
        QVERIFY(animation->LoadAnimation(path));
        QVERIFY(file_load_error.isEmpty());
        QVERIFY(!animation->frame_list.isEmpty());
        view->ReportMissingTextFonts(); // drops the load-time image pool, like the real handler
        view->MoveToFrame(animation->frame_list.last()); // later slots expect AddFrame() to append
        QFile::remove(path);
    }

    void NewerLibraryIsRefusedKeptAndNeverOverwritten()
    {
        AddFrame();
        DrawStick(QPointF(300, 100), QPointF(300, 200));
        QVERIFY(view->AddStickFigureToLibrary("keep me") != nullptr);
        const QString path = QDir::temp().filePath("sam_newer_library.samlib");

        // build a library file whose stick is newer, then put the buffer back to normal
        StickData *library_stick = stick_library_buffer->stick_figures.last()->stick_list[0];
        library_stick->version = StickData::CURRENT_VERSION + 1;
        view->SaveLibrary(path);
        library_stick->version = StickData::CURRENT_VERSION;
        QFile written(path);
        QVERIFY(written.open(QIODevice::ReadOnly));
        const QByteArray newer_bytes = written.readAll();
        written.close();

        FrameData *buffer_before = stick_library_buffer;
        const int figures_before = stick_library_buffer->stick_figures.count();
        const int rows_before = my_current_library_widget->count();

        ModalDismisser dismisser;
        QVERIFY(!view->LoadLibrary(path));
        QTRY_VERIFY(dismisser.dismissed >= 1);          // the user was told
        QVERIFY(stick_library_buffer == buffer_before);  // the open library is exactly as it was
        QCOMPARE(stick_library_buffer->stick_figures.count(), figures_before);
        QCOMPARE(my_current_library_widget->count(), rows_before);

        // "Save current library" writes the buffer to the selected row's file: it must not be
        // allowed to replace the newer file with another library's contents
        const int shown = dismisser.dismissed;
        view->SaveLibrary(path);
        QTRY_VERIFY(dismisser.dismissed > shown);       // and it says so
        QFile after(path);
        QVERIFY(after.open(QIODevice::ReadOnly));
        QCOMPARE(after.readAll(), newer_bytes);
        after.close();

        // a file that loads fine lifts nothing but is itself unaffected by the refusal list
        const QString good = QDir::temp().filePath("sam_good_library.samlib");
        view->SaveLibrary(good);
        QVERIFY(view->LoadLibrary(good));
        QVERIFY(file_load_error.isEmpty());
        QFile::remove(good);
        QFile::remove(path);
    }

    // exercises the exact destructor cascade Widget::~Widget()'s `delete view` triggers
    // (MyView -> Animation -> Frame -> StickFigure -> stick) with an IMAGE stick present,
    // on a throwaway MyView instance — proves removing undoFlag's guard from
    // ~StickFigure() didn't turn app shutdown into a crash: scene->removeItem() now runs
    // unconditionally, and this is where it would fault if `scene` weren't still valid.
    void ViewDestructorHandlesImageStickWithoutCrash()
    {
        // MyView's constructor replaces the global library buffer and its destructor frees it: without
        // this the suite's own view kept a dangling stick_library_buffer, and every later library add
        // wrote into freed memory. Restored from a destructor, so an early return restores it too
        struct KeepLibrary {
            FrameData *library = stick_library_buffer;
            ~KeepLibrary() { stick_library_buffer = library; }
        } keep_library;
        MyView *throwaway_view = new MyView();
        throwaway_view->setScene(scene);
        throwaway_view->my_animation->scene = scene;
        Frame *throwaway_frame = throwaway_view->SetUpFrame(0);
        throwaway_view->MoveToFrame(throwaway_frame);
        StickFigure *figure = throwaway_frame->AddStickFigure(my_stick_figure_widget_list);

        StickData *img_stick = new StickData();
        img_stick->my_line = QLineF(50, 50, 50, 150);
        // see UndoAddFrameFreesImageStick: the view is attached before the switch to IMAGE
        StickGraphicsItem *img_stick_view = FramePresenter::AttachView(img_stick, scene);
        img_stick_view->my_stick_figure = figure;
        img_stick->stick_type = StickData::IMAGE;
        QImage image(8, 8, QImage::Format_ARGB32);
        image.fill(Qt::green);
        img_stick->SetSingleImage(image, "shutdown-check");
        figure->stick_list.append(img_stick);
        figure->master_stick = img_stick;
        figure->current_stick = img_stick;

        delete throwaway_view; // same cascade as Widget::~Widget()'s `delete view`
    }

    // Prep A for REFACTOR_PLAN.md Phase 2c: synthetic QTest mouse events driven through the
    // REAL mousePressEvent/mouseMoveEvent/mouseReleaseEvent overrides, not the DrawStick()/
    // StoreUndo() helpers used elsewhere that call model methods directly. This is the one
    // code path (interactive drawing/dragging) no other test in this suite exercises, and
    // exactly the surface Phase 2c's StickGraphicsItem/FramePresenter split touches most.
    //
    // view->mapFromScene(...) is used instead of hand-computed pixel coordinates because the
    // scene-to-viewport transform depends on QGraphicsView's default centering/alignment,
    // which this test doesn't need to (and shouldn't) hardcode.
    void DrawViaRealMouseEvents()
    {
        AddFrame();
        view->resize(800, 600);
        view->SetTool(DRAW);
        int sticks_before = CurrentStickFigure()->stick_list.count();

        QPoint p1 = view->mapFromScene(QPointF(100, 100));
        QPoint p2 = view->mapFromScene(QPointF(100, 200));
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, p1);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, p2);

        QCOMPARE(CurrentStickFigure()->stick_list.count(), sticks_before + 1);
        StickData *drawn = CurrentStickFigure()->stick_list.last();
        QVERIFY(drawn->view && scene->items().contains(drawn->view));
        QCOMPARE(drawn->stick_type, (int)StickData::LINE);
        // regression: a brand-new figure's first stick (= its master) used to keep the
        // StickGraphicsItem constructor's default red handle brush forever, since
        // DrawCmd() never painted it green the way StartDrawing()'s own doc comment
        // says it should - only a later, unrelated AddHandles() call (SetMaster/merge/
        // split/paste) happened to fix it up
        QCOMPARE(drawn, CurrentStickFigure()->master_stick);
        QCOMPARE(drawn->view->stick_handle[0]->brush().color(), QColor(Qt::green));

        view->SetTool(NOTOOL);
    }

    // exercises a real drag gesture (mousePress + several mouseMove + mouseRelease) through
    // the NOTOOL/CLAMP rotate path, then undo/redo — the multi-event-gesture shape
    // FrameUndoCommand's design depends on (StoreUndo() captures "before" at press time;
    // "after" is captured lazily on the first undo — see myview.cpp), now driven by real
    // QTest-synthesized events end to end instead of calling the model methods directly.
    void DragRotateViaRealMouseEventsIsUndoable()
    {
        AddFrame();
        view->resize(800, 600);
        DrawStick(QPointF(400, 100), QPointF(400, 200));
        int figure_index = CurrentFrame()->stick_figures.indexOf(CurrentStickFigure());
        QLineF original_line = CurrentStickFigure()->stick_list[0]->my_line;

        view->SetTool(NOTOOL);
        QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                           view->mapFromScene(QPointF(400, 200)));
        for (int i = 1; i <= 5; i++) {
            QTest::mouseMove(view->viewport(),
                              view->mapFromScene(QPointF(400 + i * 10, 200 - i * 5)));
        }
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                             view->mapFromScene(QPointF(450, 175)));

        QLineF dragged_line = CurrentFrame()->stick_figures[figure_index]->stick_list[0]->my_line;
        QVERIFY(dragged_line != original_line);

        view->undo_stack->undo();
        QCOMPARE(CurrentFrame()->stick_figures[figure_index]->stick_list[0]->my_line, original_line);

        view->undo_stack->redo();
        QCOMPARE(CurrentFrame()->stick_figures[figure_index]->stick_list[0]->my_line, dragged_line);

        view->SetTool(NOTOOL);
    }

    // The texture arrow handle: the on-canvas editor for a texture's offset/angle/scale, which
    // before it existed had no handle at all. Driven through the REAL mouse events, because the
    // interesting half is the pick PRIORITY — the spec puts the arrow below the transformation
    // box and below the stick's own endpoint handles, so a press has to fall through to the
    // ordinary rotate whenever the arrow lies over one of those.
    void TextureArrowDragsOffsetAngleAndScale()
    {
        AddFrame();
        view->resize(800, 600);
        // uno stick RECT lontano dal centro, con un riempimento a texture da manovrare
        DrawStick(QPointF(300, 300), QPointF(300, 400));
        StickData *stick = CurrentStickFigure()->stick_list.last();
        stick->stick_type = StickData::RECT;
        QImage tile(20, 20, QImage::Format_ARGB32);
        tile.fill(Qt::yellow);
        stick->brush = QBrush(tile);
        CurrentStickFigure()->current_stick = stick;
        view->SetTool(NOTOOL);

        // spenta, la freccia non esiste: né disegnata né afferrabile
        QPointF tail, tip;
        view->show_fill_texture_arrow = false;
        QVERIFY(!view->TextureArrowPoints(true, &tail, &tip));

        view->show_fill_texture_arrow = true;
        QVERIFY(view->TextureArrowPoints(true, &tail, &tip));
        // offset 0 -> coda ACCANTO allo stick, non su P1 né sul punto medio nudo: la freccia si
        // afferra per ULTIMA, quindi una coda su una maniglia di stick — o, per uno stick
        // diritto il cui bounding box è degenere, su una maniglia laterale della transformation
        // box, che gli cade addosso — resterebbe coperta per sempre e l'offset non si potrebbe
        // mai trascinare. È la proprietà a contare, non la formula: coda E punta devono stare
        // fuori dal raggio di presa di tutto ciò che ha priorità più alta.
        QCOMPARE(tail, view->TextureArrowAnchor(stick, 0.0));
        for(const QPointF &grab : { stick->my_line.p1(), stick->my_line.p2(),
                                    stick->my_line.pointAt(0.5) }){
            QVERIFY(QLineF(tail, grab).length() > 10.0);  // 10 == handle_size, il raggio di presa
            QVERIFY(QLineF(tip, grab).length() > 10.0);
        }
        // scala 1 e tile da 20 px -> la freccia è lunga esattamente una tile
        QVERIFY(qAbs(QLineF(tail, tip).length() - 20.0) < 1e-6);
        // il contorno è una tinta unita: nessuna seconda freccia
        QVERIFY(!view->TextureArrowPoints(false, &tail, &tip));

        // --- trascina la PUNTA: angolo e scala insieme
        const int undo_before = view->undo_stack->index();
        QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                          view->mapFromScene(tip));
        QTest::mouseMove(view->viewport(), view->mapFromScene(tip + QPointF(30, 30)));
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                            view->mapFromScene(tip + QPointF(30, 30)));
        TextureXf dragged = ReadTextureXf(stick->brush);
        QVERIFY(dragged.scale > 1.5);                   // allungata
        QVERIFY(qAbs(dragged.angle) > 5.0);             // e ruotata
        QCOMPARE(dragged.offset, QPointF(0, 0));        // la punta non tocca l'offset
        // tutto il trascinamento è UN solo passo di undo (StoreUndo() una volta, al press)
        QCOMPARE(view->undo_stack->index(), undo_before + 1);
        view->undo_stack->undo();
        QVERIFY(qAbs(ReadTextureXf(CurrentStickFigure()->stick_list.last()->brush).scale - 1.0) < 1e-6);
        view->undo_stack->redo();
        stick = CurrentStickFigure()->stick_list.last();

        // --- trascina la CODA: solo l'offset
        CurrentStickFigure()->current_stick = stick;
        QVERIFY(view->TextureArrowPoints(true, &tail, &tip));
        const TextureXf before_move = ReadTextureXf(stick->brush);
        QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                          view->mapFromScene(tail));
        QTest::mouseMove(view->viewport(), view->mapFromScene(tail + QPointF(-40, 25)));
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                            view->mapFromScene(tail + QPointF(-40, 25)));
        const TextureXf moved = ReadTextureXf(CurrentStickFigure()->stick_list.last()->brush);
        QVERIFY(QLineF(moved.offset, before_move.offset).length() > 20.0);
        QVERIFY(qAbs(moved.scale - before_move.scale) < 1e-6); // la coda non tocca la scala
        QVERIFY(qAbs(moved.angle - before_move.angle) < 1e-6); // né l'angolo

        // --- priorità: con la coda spinta SOPRA una maniglia dello stick, il press NON deve
        // afferrare la freccia — deve cadere nella rotazione normale, come se la freccia non
        // ci fosse. Frame nuovo, così il gesto parte dallo stesso stato pulito di
        // DragRotateViaRealMouseEventsIsUndoable() invece che da quello lasciato dai due
        // trascinamenti qui sopra.
        AddFrame();
        DrawStick(QPointF(500, 200), QPointF(500, 300));
        stick = CurrentStickFigure()->stick_list.last();
        stick->stick_type = StickData::RECT;
        QBrush on_handle(tile);
        TextureXf at_p2;
        at_p2.offset = stick->my_line.p2() - view->TextureArrowAnchor(stick, 0.0);
        WriteTextureXf(&on_handle, at_p2);
        stick->brush = on_handle;
        CurrentStickFigure()->current_stick = stick;
        view->SetTool(NOTOOL);
        QVERIFY(view->TextureArrowPoints(true, &tail, &tip));
        QCOMPARE(tail, stick->my_line.p2());
        const QLineF line_before = stick->my_line;
        QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                          view->mapFromScene(tail));
        // più di un movimento: la rotazione normale si INIZIALIZZA sul primo (come in
        // DragRotateViaRealMouseEventsIsUndoable), quindi con uno solo lo stick non gira e il
        // test non distinguerebbe "priorità rispettata" da "il press non ha fatto nulla"
        for(int i = 1; i <= 5; i++)
            QTest::mouseMove(view->viewport(), view->mapFromScene(tail + QPointF(9*i, -4*i)));
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                            view->mapFromScene(tail + QPointF(45, -20)));
        StickData *after = CurrentStickFigure()->stick_list.last();
        QCOMPARE(ReadTextureXf(after->brush).offset, at_p2.offset); // la texture non si è mossa
        QVERIFY(after->my_line != line_before);                     // lo stick sì
        view->show_fill_texture_arrow = false;
        view->SetTool(NOTOOL);
    }

    // Full DRAWPOLY gesture through the real mouse/keyboard event overrides: two clicks
    // for the base line, three vertex clicks, Enter to finish. Also pins the per-vertex
    // undo granularity (each vertex click is its own StoreUndo()) and that stored
    // vertices are normalized-local (their scene mapping matches the click position).
    void DrawPolygonViaRealMouseEvents()
    {
        AddFrame();
        view->resize(800, 600);
        view->SetTool(DRAWPOLY);
        int sticks_before = CurrentStickFigure()->stick_list.count();

        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                          view->mapFromScene(QPointF(100, 100)));
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                          view->mapFromScene(QPointF(100, 200)));
        QCOMPARE(CurrentStickFigure()->stick_list.count(), sticks_before + 1);
        StickData *drawn = CurrentStickFigure()->stick_list.last();
        QCOMPARE(drawn->stick_type, (qint32)StickData::POLYGON);

        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                          view->mapFromScene(QPointF(200, 150)));
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                          view->mapFromScene(QPointF(250, 250)));
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                          view->mapFromScene(QPointF(150, 300)));
        QCOMPARE(drawn->polygon_points.count(), 3);

        // i vertici sono in coordinate locali normalizzate: rimappati in scena devono
        // ricadere dove si è cliccato
        QPointF first_vertex_scene = drawn->PolygonTransform().map(drawn->polygon_points[0]);
        QVERIFY(QLineF(first_vertex_scene, QPointF(200, 150)).length() < 0.01);

        QTest::keyClick(view, Qt::Key_Return); // chiude la sessione

        // granularità per-vertice: un undo toglie SOLO l'ultimo vertice (il frame viene
        // ricostruito dallo snapshot, quindi lo stick va ripescato dalla lista)
        view->undo_stack->undo();
        StickData *restored = CurrentFrame()->stick_figures.last()->stick_list.last();
        QCOMPARE(restored->stick_type, (qint32)StickData::POLYGON);
        QCOMPARE(restored->polygon_points.count(), 2);

        view->undo_stack->redo();
        restored = CurrentFrame()->stick_figures.last()->stick_list.last();
        QCOMPARE(restored->polygon_points.count(), 3);

        view->SetTool(NOTOOL);
    }

    // Group D bug 1: clicking an existing polygon's edge with DRAWPOLY adds exactly ONE
    // vertex and does NOT leave an extend-session open (it used to; the user's next click
    // then silently added a second vertex -> "two vertices per click", polygons only).
    void ExistingPolygonEdgeClickAddsOneVertexNoSession()
    {
        AddFrame();
        view->resize(800, 600);
        view->SetTool(DRAWPOLY);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(QPointF(100, 100)));
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(QPointF(100, 200)));
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(QPointF(200, 150)));
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(QPointF(250, 250)));
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(QPointF(150, 300)));
        QTest::keyClick(view, Qt::Key_Return); // chiude la sessione di disegno
        StickData *poly = CurrentStickFigure()->stick_list.last();
        QCOMPARE(poly->polygon_points.count(), 3);

        // click on the edge midpoint between vertex0 (200,150) and vertex1 (250,250)
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(QPointF(225, 200)));
        QCOMPARE(poly->polygon_points.count(), 4); // esattamente un vertice aggiunto

        // NESSUNA sessione aperta: un click lontano NON deve aggiungere un secondo vertice
        // al poligono (avvia semmai un nuovo poligono, che è un altro stick)
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(QPointF(600, 500)));
        QCOMPARE(poly->polygon_points.count(), 4);

        view->SetTool(NOTOOL);
    }

    // DRAWMULTI end to end: every click extends the path (first/last click = P1/P2,
    // the clicks between become interior vertices), Enter finalizes, Esc cancels the
    // whole stick (deleting it, since by then it is already committed to the figure)
    void DrawMultilineViaRealMouseEvents()
    {
        AddFrame();
        view->resize(800, 600);
        view->SetTool(DRAWMULTI);
        int sticks_before = CurrentStickFigure()->stick_list.count();

        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                          view->mapFromScene(QPointF(100, 100)));
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                          view->mapFromScene(QPointF(180, 120)));
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                          view->mapFromScene(QPointF(240, 80)));
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                          view->mapFromScene(QPointF(300, 140)));
        QTest::keyClick(view, Qt::Key_Return);

        QCOMPARE(CurrentStickFigure()->stick_list.count(), sticks_before + 1);
        StickData *drawn = CurrentStickFigure()->stick_list.last();
        QCOMPARE(drawn->stick_type, (qint32)StickData::MULTILINE);
        QCOMPARE(drawn->polygon_points.count(), 2); // i click intermedi
        QCOMPARE(drawn->vertex_widths.count(), 4);
        QVERIFY(QLineF(drawn->my_line.p1(), QPointF(100, 100)).length() < 0.01);
        QVERIFY(QLineF(drawn->my_line.p2(), QPointF(300, 140)).length() < 0.01);
        // il secondo click è diventato un vertice interno, fermo dove si è cliccato
        QPointF first_interior = drawn->PolygonTransform().map(drawn->polygon_points[0]);
        QVERIFY(QLineF(first_interior, QPointF(180, 120)).length() < 0.01);

        // Esc a metà disegno: lo stick già committato viene eliminato del tutto
        int count_before_cancel = CurrentStickFigure()->stick_list.count();
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                          view->mapFromScene(QPointF(400, 100)));
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                          view->mapFromScene(QPointF(450, 150)));
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                          view->mapFromScene(QPointF(500, 100)));
        QTest::keyClick(view, Qt::Key_Escape);
        QCOMPARE(CurrentStickFigure()->stick_list.count(), count_before_cancel);

        view->SetTool(NOTOOL);
    }

    // DRAWMULTI branches, end to end: a click on a vertex handle makes the next clicks grow
    // a branch from that vertex — mid-session, and on a finished line when the handle is
    // clicked without being dragged (a drag still moves the vertex, and leaves no session
    // open). Rendered, the branch hangs from its vertex: drawn as the flat chain, the line
    // would run a fake edge from the branch tip to P2 through the "unpainted" probe
    void DrawBranchedMultilineViaRealMouseEvents()
    {
        AddFrame();
        view->resize(800, 600);
        view->SetTool(DRAWMULTI);
        auto click = [this](QPointF p) {
            QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(p));
        };
        auto index_of = [](const QPolygonF &v, QPointF p) {
            for (int i = 0; i < v.count(); i++)
                if (QLineF(v[i], p).length() < 0.01) return i;
            return -1;
        };
        auto top_command = [this]() { return view->undo_stack->command(view->undo_stack->index() - 1); };

        click(QPointF(100, 100));
        click(QPointF(200, 100));
        click(QPointF(300, 100));
        click(QPointF(200, 100)); // maniglia del vertice interno: origine del ramo, nessun dato toccato
        click(QPointF(200, 200));
        click(QPointF(200, 300)); // il ramo prosegue dal suo ultimo punto
        QTest::keyClick(view, Qt::Key_Return);

        StickData *ml = CurrentStickFigure()->stick_list.last();
        QCOMPARE(ml->stick_type, (qint32)StickData::MULTILINE);
        QVERIFY(QLineF(ml->my_line.p1(), QPointF(100, 100)).length() < 0.01);
        QVERIFY(QLineF(ml->my_line.p2(), QPointF(300, 100)).length() < 0.01);
        QPolygonF verts = ml->view->SceneVertices();
        QCOMPARE(verts.count(), 5);
        QCOMPARE(ml->vertex_widths.count(), 5);
        QList<qint32> parents = ml->MultilineParents();
        int junction = index_of(verts, QPointF(200, 100));
        int b1 = index_of(verts, QPointF(200, 200));
        int b2 = index_of(verts, QPointF(200, 300));
        QVERIFY(junction > 0 && b1 > 0 && b2 > 0);
        QCOMPARE(parents[junction], 0);
        QCOMPARE(parents[verts.count() - 1], junction); // main line: P1 -> (200,100) -> P2
        QCOMPARE(parents[b1], junction);
        QCOMPARE(parents[b2], b1);

        {
            StickData copy;
            copy.CopyFrom(*ml);
            copy.pen = QPen(Qt::black, 8, Qt::SolidLine, Qt::FlatCap);
            copy.vertex_widths = {8, 8, 8, 8, 8};
            QGraphicsScene render_scene;
            render_scene.setSceneRect(0, 0, 400, 400);
            render_scene.addItem(new StickGraphicsItem(&copy)); // la scena possiede la view
            QImage img(400, 400, QImage::Format_ARGB32);
            img.fill(Qt::white);
            QPainter painter(&img);
            render_scene.render(&painter, QRectF(0, 0, 400, 400), QRectF(0, 0, 400, 400));
            painter.end();
            auto painted = [&img](int x, int y) { return img.pixelColor(x, y) != QColor(Qt::white); };
            QVERIFY2(painted(200, 250), "the branch is not drawn");
            QVERIFY2(painted(150, 100) && painted(250, 100), "the main line is not drawn");
            QVERIFY2(!painted(250, 200), "drawn as a flat chain: a fake edge runs from the branch tip to P2");
        }

        // one undo removes the last branch point, redo brings it back
        view->undo_stack->undo();
        ml = CurrentStickFigure()->stick_list.last();
        QCOMPARE(ml->view->SceneVertices().count(), 4);
        QCOMPARE(index_of(ml->view->SceneVertices(), QPointF(200, 300)), -1);
        view->undo_stack->redo();
        ml = CurrentStickFigure()->stick_list.last();
        QCOMPARE(ml->view->SceneVertices().count(), 5);

        // finished line: clicking the P1 handle without dragging reopens the session (and
        // takes no undo step), the next click branches from P1, Esc keeps the line
        int sticks = CurrentStickFigure()->stick_list.count();
        const QUndoCommand *top = top_command();
        click(QPointF(100, 100));
        QCOMPARE(top_command(), top);
        click(QPointF(100, 200));
        QTest::keyClick(view, Qt::Key_Escape);
        QCOMPARE(CurrentStickFigure()->stick_list.count(), sticks);
        ml = CurrentStickFigure()->stick_list.last();
        verts = ml->view->SceneVertices();
        QCOMPARE(verts.count(), 6);
        int b3 = index_of(verts, QPointF(100, 200));
        QVERIFY(b3 > 0);
        QCOMPARE(ml->MultilineParents()[b3], 0);
        QVERIFY(QLineF(ml->my_line.p2(), QPointF(300, 100)).length() < 0.01);

        // a real drag still moves the vertex, as one undo step, and opens no session: a
        // click far away then starts a NEW line instead of adding to this one
        QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(QPointF(200, 200)));
        QTest::mouseMove(view->viewport(), view->mapFromScene(QPointF(230, 230)));
        QTest::mouseMove(view->viewport(), view->mapFromScene(QPointF(260, 240)));
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(QPointF(260, 240)));
        verts = ml->view->SceneVertices();
        QVERIFY(index_of(verts, QPointF(260, 240)) > 0);
        QCOMPARE(index_of(verts, QPointF(200, 200)), -1);
        QVERIFY(top_command() != top);
        click(QPointF(600, 500));
        QCOMPARE(ml->view->SceneVertices().count(), 6);
        QTest::keyClick(view, Qt::Key_Escape); // annulla la nuova linea appena iniziata
        QCOMPARE(CurrentStickFigure()->stick_list.count(), sticks);

        view->SetTool(NOTOOL);
    }

    // Deleting multiline vertices, end to end: Alt+click works mid-session too (it used to
    // be ignored there, and a plain handle click reopens a session, so it looked broken),
    // a vertex takes the branches growing out of it along (branches of branches too), and
    // Ctrl-selected vertices go with the Delete key — the whole stick once one vertex would
    // be left
    void DeleteMultilineVerticesWithAltAndDeleteKey()
    {
        AddFrame();
        view->resize(800, 600);
        view->SetTool(DRAWMULTI);
        auto click = [this](QPointF p, Qt::KeyboardModifiers mods = Qt::NoModifier) {
            QTest::mouseClick(view->viewport(), Qt::LeftButton, mods, view->mapFromScene(p));
        };
        auto index_of = [](const QPolygonF &v, QPointF p) {
            for (int i = 0; i < v.count(); i++)
                if (QLineF(v[i], p).length() < 0.01) return i;
            return -1;
        };
        int sticks = CurrentStickFigure()->stick_list.count();
        click(QPointF(100, 100));
        click(QPointF(200, 100));
        click(QPointF(300, 100));
        click(QPointF(200, 100)); // branch from J...
        click(QPointF(200, 200));
        click(QPointF(200, 300));
        click(QPointF(200, 200)); // ...and a branch of the branch, from B1
        click(QPointF(260, 200));
        StickData *ml = CurrentStickFigure()->stick_list.last();
        QCOMPARE(ml->view->SceneVertices().count(), 6);

        // mid-session Alt+click on B1: B1, the rest of its branch and its own branch go
        click(QPointF(200, 200), Qt::AltModifier);
        QPolygonF verts = ml->view->SceneVertices();
        QCOMPARE(verts.count(), 3);
        for (QPointF gone : {QPointF(200, 200), QPointF(200, 300), QPointF(260, 200)})
            QCOMPARE(index_of(verts, gone), -1);
        // the session is still open and resumes the main line
        click(QPointF(400, 100));
        QTest::keyClick(view, Qt::Key_Return);
        QVERIFY(QLineF(ml->my_line.p2(), QPointF(400, 100)).length() < 0.01);
        QCOMPARE(ml->view->SceneVertices().count(), 4);

        // finished line: Alt+click on J closes the main line over it
        click(QPointF(200, 100), Qt::AltModifier);
        verts = ml->view->SceneVertices();
        QCOMPARE(verts.count(), 3);
        QCOMPARE(index_of(verts, QPointF(200, 100)), -1);

        // Ctrl-select + Delete: one vertex...
        view->SetTool(NOTOOL);
        click(QPointF(300, 100), Qt::ControlModifier);
        QCOMPARE(ml->view->selected_vertices.count(), 1);
        QTest::keyClick(view, Qt::Key_Delete);
        QCOMPARE(CurrentStickFigure()->stick_list.count(), sticks + 1); // a vertex, not the stick
        QCOMPARE(ml->view->SceneVertices().count(), 2);
        QVERIFY(ml->view->selected_vertices.isEmpty());
        // ...one undo brings it back
        view->undo_stack->undo();
        ml = CurrentStickFigure()->stick_list.last();
        QCOMPARE(ml->view->SceneVertices().count(), 3);
        // two vertices of a three-vertex line: one would be left, so the stick goes whole
        click(QPointF(300, 100), Qt::ControlModifier);
        click(QPointF(400, 100), Qt::ControlModifier | Qt::ShiftModifier);
        QCOMPARE(ml->view->selected_vertices.count(), 2);
        QTest::keyClick(view, Qt::Key_Delete);
        QCOMPARE(CurrentStickFigure()->stick_list.count(), sticks);
    }

    // The "Vertex cap" choice (MyView::SetVertexCap(), what the multiline panel's combo
    // calls): the vertices drawn next get it, every vertex a branch involves comes out round
    // whatever it is, and with vertices Ctrl-selected it also changes theirs, as one undo step
    void MultilineVertexCapDrawingAndSelection()
    {
        struct Restore { MyView *v; ~Restore() { v->my_vertex_cap = StickData::CAP_ROUND; } } restore{view};
        AddFrame();
        view->resize(800, 600);
        auto click = [this](QPointF p, Qt::KeyboardModifiers mods = Qt::NoModifier) {
            QTest::mouseClick(view->viewport(), Qt::LeftButton, mods, view->mapFromScene(p));
        };
        const qint32 S = StickData::CAP_SHARP, R = StickData::CAP_ROUND, B = StickData::CAP_BEVEL;
        view->SetVertexCap(S);
        view->SetTool(DRAWMULTI);
        click(QPointF(100, 100));
        click(QPointF(200, 100));
        click(QPointF(300, 150));
        QTest::keyClick(view, Qt::Key_Return);
        StickData *ml = CurrentStickFigure()->stick_list.last();
        QCOMPARE(ml->MultilineCaps(), (QList<qint32>{S, S, S}));

        // a branch from J: J and the branch vertex round, the rest untouched
        click(QPointF(200, 100)); // handle click without drag: reopens the session from J
        click(QPointF(200, 200));
        QTest::keyClick(view, Qt::Key_Return);
        QCOMPARE(ml->MultilineCaps(), (QList<qint32>{S, R, R, S}));

        // Ctrl-select P2 and pick Bevel: P2 changes, one undo puts it back
        view->SetTool(NOTOOL);
        click(QPointF(300, 150), Qt::ControlModifier);
        QCOMPARE(ml->view->selected_vertices.count(), 1);
        view->SetVertexCap(B);
        QCOMPARE(ml->MultilineCaps(), (QList<qint32>{S, R, R, B}));
        view->undo_stack->undo();
        ml = CurrentStickFigure()->stick_list.last();
        QCOMPARE(ml->MultilineCaps(), (QList<qint32>{S, R, R, S}));
        QCOMPARE(view->my_vertex_cap, B); // the choice itself is not undone: it is the drawing setting

        // and the next line is drawn with it
        view->SetTool(DRAWMULTI);
        click(QPointF(100, 400));
        click(QPointF(200, 400));
        click(QPointF(300, 450));
        QTest::keyClick(view, Qt::Key_Return);
        QCOMPARE(CurrentStickFigure()->stick_list.last()->MultilineCaps(), (QList<qint32>{B, B, B}));
        view->SetTool(NOTOOL);
    }

    void ChangeMasterKeepsPolygonShape()   { ChangeMasterKeepsVertexShape(StickData::POLYGON); }
    void ChangeMasterKeepsMultilineShape() { ChangeMasterKeepsVertexShape(StickData::MULTILINE); }
    void ChangeMasterKeepsTransformedMultilineShape() { ChangeMasterKeepsVertexShape(StickData::MULTILINE, true); }
    void ChangeMasterKeepsVectorShape() { ChangeMasterKeepsVertexShape(StickData::VECTOR, true); }

    // The Stick Transform (local_xf.offset/_angle/_scale, record version 9) moves the shape of
    // EVERY type on top of its own geometry, while the skeleton stays put. Rendered on a RECT
    // (painted inside the stick's frame) and a LINE (painted in scene coordinates, and whose frame
    // comes from the line: a LINE never keeps img_angle). Then the version-9 round trip, and an old
    // record's placement — IMAGE, POLYGON and TEXT kept theirs in img_offset/img_angle_offset, an
    // IMAGE its scale in img_*_scale — moved into the transform with the very same drawn frame
    void StickTransformMovesEveryTypeAndMigratesOldPlacement()
    {
        auto render = [](StickData &d) {
            QGraphicsScene render_scene;
            render_scene.setSceneRect(0, 0, 400, 400);
            StickGraphicsItem *item = new StickGraphicsItem(&d); // la scena possiede la view
            render_scene.addItem(item);
            item->Refresh(0);
            QImage img(400, 400, QImage::Format_ARGB32_Premultiplied);
            img.fill(Qt::transparent);
            QPainter painter(&img);
            render_scene.render(&painter, QRectF(0, 0, 400, 400), QRectF(0, 0, 400, 400));
            painter.end();
            return img;
        };
        auto painted = [](const QImage &img, QPointF p) { return qAlpha(img.pixel(p.toPoint())) > 0; };

        // RECT 20 wide on a vertical stick: its frame is the scene's, translated to P1
        StickData rect;
        rect.stick_type = StickData::RECT;
        rect.my_line = QLineF(100, 100, 100, 200);
        rect.img_w_scale = 20;
        rect.brush = QBrush(Qt::black);
        QVERIFY(painted(render(rect), QPointF(100, 150)));
        rect.local_xf.offset = QPointF(60, 0);
        QImage moved = render(rect);
        QVERIFY2(painted(moved, QPointF(160, 150)) && !painted(moved, QPointF(100, 150)),
                 "the offset did not move the rect");
        rect.local_xf.scale = QPointF(2, 1);   // across the stick: 40 wide now
        QVERIFY2(painted(render(rect), QPointF(177, 150)), "the width scale did not widen the rect");
        {
            StickGraphicsItem item(&rect);
            item.Refresh(0);
            QVERIFY2(item.boundingRect().contains(QPointF(177, 150)),
                     "the bounding rect leaves the moved shape out");
        }

        // LINE: the offset runs ALONG the stick, read off the line and not off its stale img_angle
        StickData line;
        line.stick_type = StickData::LINE;
        line.my_line = QLineF(100, 100, 100, 200);
        line.img_angle = 123;
        line.pen = QPen(Qt::black, 6);
        line.local_xf.offset = QPointF(0, 50);
        QImage slid = render(line);
        QVERIFY2(painted(slid, QPointF(100, 230)) && !painted(slid, QPointF(100, 120)),
                 "the offset did not slide the line along itself");
        line.local_xf.offset = QPointF(0, 0);
        line.local_xf.angle = 90;              // about P1: the stick's +y onto the scene's -x
        QImage turned = render(line);
        QVERIFY2(painted(turned, QPointF(50, 100)) && !painted(turned, QPointF(100, 150)),
                 "the rotation did not turn the line about P1");

        // version 9 round trip, and Clone()
        StickData source;
        source.local_xf.offset = QPointF(3, -4);
        source.local_xf.angle = 12.5f;
        source.local_xf.scale = QPointF(0.5, 2);
        QByteArray bytes;
        {
            QDataStream out(&bytes, QIODevice::WriteOnly);
            out << source;
        }
        StickData loaded;
        {
            QDataStream in(&bytes, QIODevice::ReadOnly);
            in >> loaded;
        }
        QCOMPARE(loaded.local_xf.offset, source.local_xf.offset);
        QCOMPARE(loaded.local_xf.angle, source.local_xf.angle);
        QCOMPARE(loaded.local_xf.scale, source.local_xf.scale);
        StickData *clone = source.Clone();
        QCOMPARE(clone->local_xf.scale, source.local_xf.scale);
        delete clone;

        // a version-8 record: its placement becomes the transform, with the same drawn frame
        auto load_as_v8 = [](StickData &old) {
            old.version = 8;
            QByteArray v8;
            {
                QDataStream out(&v8, QIODevice::WriteOnly);
                out << old;
            }
            StickData *read = new StickData;
            QDataStream in(&v8, QIODevice::ReadOnly);
            in >> *read;
            return read;
        };
        auto same = [](const QTransform &a, const QTransform &b) {
            for (QPointF p : {QPointF(0, 0), QPointF(1, 0), QPointF(0, 1), QPointF(0.3, 0.7)})
                if (QLineF(a.map(p), b.map(p)).length() > 1e-4)
                    return false;
            return true;
        };
        StickData poly;
        poly.stick_type = StickData::POLYGON;
        poly.my_line = QLineF(100, 100, 160, 180);
        poly.img_angle = float(-qAtan2(60, 80) * 180.0 / M_PI);
        poly.img_offset = QPointF(7, -3);
        poly.img_angle_offset = 30;
        poly.polygon_points << QPointF(0, 0) << QPointF(0.3, 0.5) << QPointF(0, 1);
        const QTransform poly_before = poly.PolygonTransform();
        StickData *poly_after = load_as_v8(poly);
        QVERIFY2(same(poly_before, poly_after->PolygonTransform()), "a migrated polygon moved");
        QCOMPARE(poly_after->img_offset, QPointF(0, 0));
        QCOMPARE(poly_after->img_angle_offset, 0);
        QCOMPARE(poly_after->local_xf.angle, 30.0f);
        QCOMPARE(poly_after->version, StickData::CURRENT_VERSION);
        delete poly_after;

        // TEXT: its frame (stick.cpp's TextFrame()) is the shape frame turned by
        // img_angle_offset + 90, then img_offset — rebuilt here for both records
        auto text_frame = [](const StickData &d) {
            QTransform t = d.ShapeFrame();
            t.rotate(d.img_angle_offset + 90);
            t.translate(d.img_offset.x(), d.img_offset.y());
            return t;
        };
        StickData text;
        text.stick_type = StickData::TEXT;
        text.my_line = poly.my_line;
        text.img_angle = poly.img_angle;
        text.text = "x";
        text.img_offset = QPointF(5, 2);
        text.img_angle_offset = 20;
        const QTransform text_before = text_frame(text);
        StickData *text_after = load_as_v8(text);
        QVERIFY2(same(text_before, text_frame(*text_after)), "a migrated text moved");
        QCOMPARE(text_after->img_offset, QPointF(0, 0));
        delete text_after;

        // IMAGE, rendered: a 150x100 red picture, placed and turned by the old fields
        StickData image;
        image.stick_type = StickData::IMAGE;
        image.my_line = QLineF(200, 200, 200, 300);   // length 100, frame = the scene's at P1
        QImage picture(40, 20, QImage::Format_ARGB32);
        picture.fill(Qt::red);
        image.stick_img_list << new QImage(picture);
        image.img_name_list << "red";
        image.stick_img = image.stick_img_list[0];
        image.img_offset = QPointF(10, 5);
        image.img_angle_offset = 15;
        image.img_w_scale = 1.5f;
        image.img_h_scale = 2;
        QTransform place;                             // the picture's centre and axes
        place.translate(200, 200);
        place.rotate(15);
        place.translate(10, 5);
        const QImage image_before = render(image);
        StickData *image_after = load_as_v8(image);
        QCOMPARE(image_after->local_xf.scale, QPointF(1.5, 2));
        QCOMPARE(image_after->img_w_scale, 1.0f);
        const QImage image_now = render(*image_after);
        for (QPointF inside : {QPointF(0, 0), QPointF(65, 40), QPointF(-65, -40), QPointF(65, -40)})
            QVERIFY2(painted(image_before, place.map(inside)) && painted(image_now, place.map(inside)),
                     "a migrated image moved or shrank");
        for (QPointF outside : {QPointF(0, 60), QPointF(85, 0), QPointF(-85, 0)})
            QVERIFY2(!painted(image_before, place.map(outside)) && !painted(image_now, place.map(outside)),
                     "a migrated image grew");
        delete image_after;

        // a FREEHAND's img_* are its canvas placement, never the user's: left alone
        StickData canvas;
        canvas.stick_type = StickData::FREEHAND;
        canvas.img_offset = QPointF(40, 0);
        StickData *canvas_after = load_as_v8(canvas);
        QCOMPARE(canvas_after->img_offset, QPointF(40, 0));
        QCOMPARE(canvas_after->local_xf.offset, QPointF(0, 0));
        delete canvas_after;
    }

    // A MULTILINE under a Stick Transform is edited where it is DRAWN: SceneVertices() reports the
    // transformed endpoints, and the edits that rebuild the spine from them (appending a vertex,
    // dragging an endpoint) go back through StickData::SetDrawnLine(), so what was clicked is
    // where the vertex lands and the rest of the line stays put
    void MultilineEditsWhereItIsDrawnUnderATransform()
    {
        StickData arm;  // an ancestor whose global transform reaches the line too, flip included
        arm.stick_type = StickData::LINE;
        arm.my_line = QLineF(60, 40, 100, 100);
        arm.global_xf.angle = -25;
        arm.global_xf.offset = QPointF(-8, 12);
        arm.global_xf.flip_h = true;
        StickData m;
        m.parent = &arm;
        m.stick_type = StickData::MULTILINE;
        m.my_line = QLineF(100, 100, 160, 180);
        m.img_angle = float(-qAtan2(60, 80) * 180.0 / M_PI);
        m.local_xf.offset = QPointF(20, -10);
        m.local_xf.angle = 40;
        m.local_xf.scale = QPointF(0.7, 1.6);
        m.local_xf.flip_v = true;
        m.global_xf.angle = 15;
        m.global_xf.flip_h = true;
        m.vertex_widths << 4 << 4 << 4;
        m.vertex_curvatures << 0 << 0 << 0;
        QGraphicsScene edit_scene;
        StickGraphicsItem *item = new StickGraphicsItem(&m); // la scena possiede la view
        edit_scene.addItem(item);
        m.polygon_points << m.PolygonTransform().inverted().map(QPointF(150, 120));
        // img_angle is a float: a spine rebuilt from drawn ends carries ~1e-5 px of its rounding
        auto near = [](QPointF a, QPointF b) { return QLineF(a, b).length() < 1e-3; };
        const QPolygonF drawn = item->SceneVertices();
        QVERIFY(!near(drawn.first(), m.my_line.p1())); // the drawn ends are not the spine's
        QVERIFY(near(drawn[1], QPointF(150, 120)));

        QVERIFY(item->AppendMultilineVertex(QPointF(250, 260), StickData::CAP_ROUND));
        const QPolygonF appended = item->SceneVertices();
        QCOMPARE(appended.count(), 4);
        QVERIFY2(near(appended.last(), QPointF(250, 260)), "the new end is not where it was clicked");
        for (int i = 0; i < drawn.count(); i++)
            QVERIFY2(near(appended[i], drawn[i]), "appending moved the rest of the line");

        QVERIFY(item->EditPolygonPoint(0, QPointF(80, 300)));
        const QPolygonF dragged = item->SceneVertices();
        QVERIFY2(near(dragged.first(), QPointF(80, 300)), "P1 is not where it was dragged");
        for (int i = 1; i < appended.count(); i++)
            QVERIFY2(near(dragged[i], appended[i]), "dragging P1 moved the rest of the line");
    }

    // global_xf moves a stick's shape AND every descendant's, pivoting on its own joint (P1), while
    // local_xf moves its own shape only. A descendant follows by the rotate tool's rule — a
    // stepchild only follows a stepchild ancestor — and a render clone (icons, onion skins,
    // export) keeps following, because CloneForRender() re-links the clones' parents

    void GlobalTransformMovesTheBranchAndReachesRenderClones()
    {
        auto near = [](QLineF a, QLineF b) {
            return QLineF(a.p1(), b.p1()).length() < 1e-6 && QLineF(a.p2(), b.p2()).length() < 1e-6;
        };
        StickData arm, hand;
        arm.stick_type = hand.stick_type = StickData::LINE;
        arm.my_line = QLineF(100, 100, 100, 200);     // its frame: the scene's, at P1
        hand.my_line = QLineF(100, 200, 150, 280);
        hand.parent = &arm;
        arm.children << &hand;

        arm.local_xf.offset = QPointF(0, 50);         // local: the arm alone
        QVERIFY(near(arm.DrawnLine(), QLineF(100, 150, 100, 250)));
        QVERIFY2(near(hand.DrawnLine(), hand.my_line), "a local transform reached a child");
        arm.local_xf = StickXf();

        arm.global_xf.offset = QPointF(0, 50);        // global: the arm and the hand
        QVERIFY(near(arm.DrawnLine(), QLineF(100, 150, 100, 250)));
        QVERIFY2(near(hand.DrawnLine(), QLineF(100, 250, 150, 330)), "a global offset missed the child");
        arm.global_xf.offset = QPointF(0, 0);
        arm.global_xf.angle = 90;                     // about the arm's P1: +y onto -x
        QVERIFY2(near(hand.DrawnLine(), QLineF(0, 100, -80, 150)), "a global rotation missed the child");
        arm.global_xf.angle = 0;
        arm.global_xf.flip_h = true;                  // across the arm's axis, x = 100
        QVERIFY2(near(hand.DrawnLine(), QLineF(100, 200, 50, 280)), "a global flip missed the child");

        hand.stepchild = true;                        // the rotate tool's rule: not from a plain stick
        QVERIFY(near(hand.DrawnLine(), hand.my_line));
        arm.stepchild = true;
        QVERIFY(near(hand.DrawnLine(), QLineF(100, 200, 50, 280)));
        arm.stepchild = hand.stepchild = false;

        QList<StickData*> clones = CloneForRender({&arm, &hand});
        QCOMPARE(clones[1]->parent, clones[0]);
        QVERIFY2(near(clones[1]->DrawnLine(), hand.DrawnLine()), "a render clone lost the global transform");
        QVERIFY(clones[0]->parent == nullptr);
        qDeleteAll(clones);
    }

    // The flips mirror the shape IN PLACE: a local flip about the stick's midpoint (about the image's
    // centre for an image type), so a vertical flip swaps a trapezoid's ends without moving it.
    // Then the record formats: version 10 carries the flips and global_xf, a version-9 record (local
    // offset/angle/scale only) still reads
    void StickTransformFlipsAndVersion10()
    {
        auto render = [](StickData &d) {
            QGraphicsScene render_scene;
            render_scene.setSceneRect(0, 0, 400, 400);
            StickGraphicsItem *item = new StickGraphicsItem(&d); // la scena possiede la view
            render_scene.addItem(item);
            item->Refresh(0);
            QImage img(400, 400, QImage::Format_ARGB32_Premultiplied);
            img.fill(Qt::transparent);
            QPainter painter(&img);
            render_scene.render(&painter, QRectF(0, 0, 400, 400), QRectF(0, 0, 400, 400));
            painter.end();
            return img;
        };
        auto painted = [](const QImage &img, int x, int y) { return qAlpha(img.pixel(x, y)) > 0; };
        StickData trapezoid;                          // 40 wide at P1, 10 at P2
        trapezoid.stick_type = StickData::TRAPEZOID;
        trapezoid.my_line = QLineF(100, 100, 100, 200);
        trapezoid.img_w_scale = 40;
        trapezoid.img_h_scale = 10;
        trapezoid.brush = QBrush(Qt::black);
        QImage plain = render(trapezoid);
        QVERIFY(painted(plain, 116, 110) && !painted(plain, 116, 190));
        trapezoid.local_xf.flip_v = true;
        QImage flipped = render(trapezoid);
        QVERIFY2(!painted(flipped, 116, 110) && painted(flipped, 116, 190),
                 "a vertical flip did not swap the ends in place");

        StickData poly;                               // a vertex right of the axis goes left
        poly.stick_type = StickData::POLYGON;
        poly.my_line = QLineF(100, 100, 100, 200);
        poly.local_xf.flip_h = true;
        QVERIFY(QLineF(poly.PolygonTransform().map(QPointF(0.3, 0.5)), QPointF(70, 150)).length() < 1e-6);

        StickData image;                              // an image flips about its own centre
        image.stick_type = StickData::IMAGE;
        image.img_offset = QPointF(10, -4);
        image.local_xf.flip_h = image.local_xf.flip_v = true;
        QVERIFY(QLineF(image.LocalTransform(100).map(image.img_offset), image.img_offset).length() < 1e-9);

        StickData source;
        source.local_xf.offset = QPointF(3, -4);
        source.local_xf.flip_v = true;
        source.global_xf.angle = 33;
        source.global_xf.scale = QPointF(1.5, 0.5);
        source.global_xf.flip_h = true;
        auto round_trip = [](StickData &written) {
            QByteArray bytes;
            {
                QDataStream out(&bytes, QIODevice::WriteOnly);
                out << written;
            }
            StickData *read = new StickData;
            QDataStream in(&bytes, QIODevice::ReadOnly);
            in >> *read;
            return read;
        };
        StickData *loaded = round_trip(source);
        QCOMPARE(loaded->local_xf.offset, source.local_xf.offset);
        QCOMPARE(loaded->local_xf.flip_v, true);
        QCOMPARE(loaded->global_xf.angle, 33.0f);
        QCOMPARE(loaded->global_xf.scale, QPointF(1.5, 0.5));
        QCOMPARE(loaded->global_xf.flip_h, true);
        delete loaded;
        StickData *clone = source.Clone();
        QCOMPARE(clone->global_xf.flip_h, true);
        delete clone;

        source.version = 9;                           // a version-9 record: local offset/angle/scale
        StickData *v9 = round_trip(source);
        QCOMPARE(v9->local_xf.offset, source.local_xf.offset);
        QCOMPARE(v9->local_xf.flip_v, false);
        QVERIFY(v9->global_xf.IsIdentity());
        QCOMPARE(v9->version, StickData::CURRENT_VERSION);
        delete v9;
    }

    // Draw mode on a stick an ANCESTOR transforms globally: that transform can't be baked into
    // the pixels (it is the ancestor's), so the canvas is painted through it — draw_disp must be
    // exactly what paint() applies, or strokes land away from the cursor — and must still cover
    // the viewport. Exiting re-anchors the canvas where it was painted
    void DrawModeUnderAnInheritedGlobalTransform()
    {
        AddFrame();
        view->resize(800, 600);
        StickData ancestor;
        ancestor.stick_type = StickData::LINE;
        ancestor.my_line = QLineF(300, 50, 300, 150);
        ancestor.global_xf.angle = 30;
        ancestor.global_xf.scale = QPointF(0.5, 0.8);
        ancestor.global_xf.flip_h = true;
        StickData *stick = DrawStick(QPointF(200, 200), QPointF(260, 300));
        struct Restore { StickData *s, *was; ~Restore() { s->parent = was; } } restore{stick, stick->parent};
        stick->parent = &ancestor;
        stick->stick_type = StickData::FREEHAND;
        stick->local_xf.angle = 20;                   // the local one IS baked, and reset
        view->EnterDrawMode(stick, false);
        QVERIFY(stick->local_xf.IsIdentity());
        view->draw_brush_size = 6;
        view->draw_brush_hardness = 100;
        // what paint() does with a canvas pixel, centred: ShapeFrame, internal rotation and offset,
        // and the image's own size (len * img_w_scale stick units for the whole square canvas)
        QImage &canvas = *view->draw_canvas;
        QTransform shown = stick->ShapeFrame();
        shown.rotate(stick->img_angle_offset);
        shown.translate(stick->img_offset.x(), stick->img_offset.y());
        const qreal unit_per_px = stick->my_line.length() * stick->img_w_scale / canvas.width();
        shown.scale(unit_per_px, unit_per_px);
        // the ancestor scales by 0.5/0.8: the canvas stays viewport-sized in pixels
        QVERIFY2(canvas.width() < 1.01 * QLineF(QPointF(0, 0), QPointF(view->viewport()->rect().bottomRight())).length() / view->transform().m11() + 2,
                 "a global scale-down multiplied the canvas pixels");
        const QPointF half(canvas.width() / 2.0, canvas.height() / 2.0);
        // one click = one dab; where its pixels are SHOWN must be where it was clicked
        auto dab_lands_at = [&](QPointF scene_point, QPointF *shown_at) {
            canvas.fill(Qt::transparent);
            QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                              view->mapFromScene(scene_point));
            QPointF sum;
            int count = 0;
            for (int y = 0; y < canvas.height(); y++)
                for (int x = 0; x < canvas.width(); x++)
                    if (qAlpha(canvas.pixel(x, y)) != 0) {
                        sum += QPointF(x + 0.5, y + 0.5);
                        count++;
                    }
            if (count == 0)
                return false;
            *shown_at = shown.map(sum / count - half);
            return true;
        };
        const QRect viewport = view->viewport()->rect();
        for (QPoint at : {viewport.center(), viewport.topLeft() + QPoint(15, 15),
                          viewport.bottomRight() - QPoint(15, 15)}) {
            const QPointF clicked = view->mapToScene(at);
            QPointF landed;
            QVERIFY2(dab_lands_at(clicked, &landed), "the canvas does not cover the viewport there");
            QVERIFY2(QLineF(landed, clicked).length() < 2.0, "the stroke is shown away from the cursor");
        }
        canvas.fill(Qt::transparent);
        const QPointF centre = shown.map(QPointF(0, 0));
        view->ExitDrawMode();                         // nothing painted: a 1x1 at the centre
        QTransform after = stick->ShapeFrame();
        after.rotate(stick->img_angle_offset);
        after.translate(stick->img_offset.x(), stick->img_offset.y());
        QVERIFY2(QLineF(after.map(QPointF(0, 0)), centre).length() < 1.0,
                 "exiting moved the drawing away from where it was painted");
        view->SetTool(NOTOOL);
    }

    // StickData::MoveDrawnShape()/TurnDrawnShape(), the DISPLACE tool's math: whichever set is
    // edited and whatever surrounds it (here an ancestor's mirrored, scaled, turned global, the
    // stick's own flipped and stretched local, its own global), a move takes the drawn centre exactly
    // along the drag, and a turn spins the drawn shape about that centre by the asked angle ON
    // SCREEN — the mirror is what flips the sign the set itself has to turn by
    void DisplaceMovesAndTurnsTheDrawnShapeExactly()
    {
        StickData arm;
        arm.stick_type = StickData::LINE;
        arm.my_line = QLineF(60, 40, 100, 100);
        arm.global_xf.angle = -25;
        arm.global_xf.scale = QPointF(1.5, 1.5);
        arm.global_xf.flip_h = true;
        StickData stick;
        stick.stick_type = StickData::RECT;
        stick.my_line = QLineF(100, 100, 160, 180);
        stick.img_angle = float(-qAtan2(60, 80) * 180.0 / M_PI);
        stick.parent = &arm;
        stick.local_xf.offset = QPointF(7, -3);
        stick.local_xf.angle = 20;
        stick.local_xf.scale = QPointF(0.6, 1.3);
        stick.local_xf.flip_v = true;
        stick.global_xf.angle = 10;
        stick.global_xf.scale = QPointF(1.2, 1.2);
        const QLineF skeleton = stick.my_line;
        const qreal len = stick.my_line.length();
        auto near = [](QPointF a, QPointF b) { return QLineF(a, b).length() < 1e-3; };
        // a point of the shape away from its centre, to watch it turn
        auto marker = [&] { return stick.ShapeFrame().map(stick.ShapeCentre(len) + QPointF(9, 14)); };
        for (bool global : {false, true}) {
            const QPointF centre = stick.DrawnCentre();
            stick.MoveDrawnShape(QPointF(25, -40), global);
            QVERIFY2(near(stick.DrawnCentre(), centre + QPointF(25, -40)), "the move did not follow the drag");
            const QPointF pivot = stick.DrawnCentre();
            const QPointF before = marker();
            stick.TurnDrawnShape(35, global);
            QVERIFY2(near(stick.DrawnCentre(), pivot), "the turn moved the centre");
            QTransform expected;
            expected.translate(pivot.x(), pivot.y());
            expected.rotate(35);
            expected.translate(-pivot.x(), -pivot.y());
            QVERIFY2(near(marker(), expected.map(before)), "the turn is not 35 degrees on screen about the centre");
        }
        QCOMPARE(stick.my_line, skeleton); // the skeleton never moves
    }

    // The DISPLACE tool through real mouse events: a click selects and leaves no undo step, a drag
    // on the stick moves its drawn shape (not the skeleton) as one undo step, and dragging the knob
    // a quarter turn about the centre turns the shape a quarter turn
    void DisplaceToolMovesAndTurnsViaRealMouseEvents()
    {
        struct Restore { MyView *v; ~Restore() { v->SetTool(NOTOOL); } } restore{view};
        AddFrame();
        view->resize(800, 600);
        StickData *stick = DrawStick(QPointF(200, 200), QPointF(200, 320));
        const QLineF skeleton = stick->my_line;
        view->SetTool(DISPLACE);
        auto at = [this](QPointF scene) { return view->mapFromScene(scene); };
        // QUndoStack's index stops growing at the undo limit, its signal doesn't
        QSignalSpy pushes(view->undo_stack, &QUndoStack::indexChanged);

        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(QPointF(200, 260)));
        QCOMPARE(CurrentFrame()->CurrentStick(), stick);
        QCOMPARE(pushes.count(), 0);

        const QPointF centre = stick->DrawnCentre();
        QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(QPointF(200, 260)));
        QTest::mouseMove(view->viewport(), at(QPointF(230, 270)));
        QTest::mouseMove(view->viewport(), at(QPointF(260, 280)));
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(QPointF(260, 280)));
        QCOMPARE(stick->my_line, skeleton);
        const QPointF dragged = view->mapToScene(at(QPointF(260, 280))) - view->mapToScene(at(QPointF(200, 260)));
        QVERIFY2(QLineF(stick->DrawnCentre(), centre + dragged).length() < 1e-3, "the shape did not follow the drag");
        QCOMPARE(pushes.count(), 1);

        QPointF pivot, knob;
        QVERIFY(view->DisplaceHandles(&pivot, &knob));
        const QPointF arm = knob - pivot;
        auto turned = [&](qreal degrees) { return pivot + QTransform().rotate(degrees).map(arm); };
        QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(knob));
        QTest::mouseMove(view->viewport(), at(turned(45)));
        QTest::mouseMove(view->viewport(), at(turned(90)));
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(turned(90)));
        QCOMPARE(stick->my_line, skeleton);
        QVERIFY2(QLineF(stick->DrawnCentre(), pivot).length() < 1e-3, "the turn moved the centre");
        // pixel rounding of the two mouse positions: a degree or two
        QVERIFY2(qAbs(stick->local_xf.angle - 90) < 3, qPrintable(QString("turned by %1").arg(stick->local_xf.angle)));
        QCOMPARE(pushes.count(), 2);
    }

    // StickData::KeepDrawnShape(), Alt + Plastic Move's math: after P2 moves (turning and
    // stretching the spine), re-solving the local set draws every type's outline where it was,
    // under an ancestor's mirrored non-uniform global, the stick's own uniform global and a
    // flipped, stretched, offset local. The outlines are read through the same formulas paint()
    // uses, independent of the per-type length map inside KeepDrawnShape()
    void KeepDrawnShapeHoldsEveryTypeInPlace()
    {
        StickData arm;
        arm.stick_type = StickData::LINE;
        arm.my_line = QLineF(60, 40, 100, 100);
        arm.global_xf.angle = -25;
        arm.global_xf.scale = QPointF(1.5, 0.8);
        arm.global_xf.flip_h = true;
        auto outline = [](const StickData &s) {
            const qreal len = s.my_line.length(), w = s.img_w_scale;
            switch (s.stick_type) {
            case StickData::LINE:
                return QPolygonF({s.DrawnLine().p1(), s.DrawnLine().p2()});
            case StickData::CIRCLE:
                return s.ShapeFrame().map(QPolygonF({QPointF(-w * len / 2, 0), QPointF(w * len / 2, len)}));
            case StickData::POLYGON:
            case StickData::IMAGE:
                return s.PolygonTransform().map(QPolygonF({QPointF(-0.3, 0.1), QPointF(0.4, 0.9), QPointF(0, 0.5)}));
            default: // RECT, TAPER, TRAPEZOID: widths across, the length along
                return s.ShapeFrame().map(QPolygonF({QPointF(-w / 2, 0), QPointF(w / 2, 0), QPointF(w / 2, len)}));
            }
        };
        for (int type : {int(StickData::LINE), int(StickData::RECT), int(StickData::TAPER),
                         int(StickData::CIRCLE), int(StickData::POLYGON), int(StickData::IMAGE)}) {
            StickData stick;
            stick.stick_type = type;
            stick.img_w_scale = 12;
            stick.img_offset = QPointF(3, 5);
            stick.img_angle_offset = 15;
            stick.my_line = QLineF(100, 100, 160, 180);
            stick.img_angle = float(-qAtan2(60, 80) * 180.0 / M_PI);
            stick.parent = &arm;
            stick.local_xf.offset = QPointF(7, -3);
            stick.local_xf.angle = 20;
            stick.local_xf.scale = QPointF(0.6, 1.3);
            stick.local_xf.flip_v = true;
            stick.global_xf.angle = 10;
            stick.global_xf.scale = QPointF(1.2, 1.2);
            const QPolygonF before = outline(stick);
            const QTransform frame0 = stick.ShapeFrame();
            const qreal len0 = stick.my_line.length();
            stick.my_line.setP2(QPointF(40, 210)); // turned and longer, as Manipulate() leaves it
            stick.img_angle = float(-qAtan2(stick.my_line.dx(), stick.my_line.dy()) * 180.0 / M_PI);
            stick.KeepDrawnShape(frame0, len0);
            const QPolygonF after = outline(stick);
            for (int i = 0; i < before.size(); i++)
                QVERIFY2(QLineF(before[i], after[i]).length() < 1e-3,
                         qPrintable(QString("type %1 point %2 moved by %3").arg(type).arg(i)
                                    .arg(QLineF(before[i], after[i]).length())));
            QVERIFY(stick.local_xf.flip_v && !stick.local_xf.flip_h);
        }
    }

    // Plastic Move's modifiers through real mouse events, on a parent -> child -> grandchild chain.
    // Alt on a plain LINE (also TAPER/RECT/CIRCLE, spec) is a normal Plastic Move: the shape follows
    // and the child's P1 is re-anchored on the end. On a TRAPEZOID, Ctrl alone then Ctrl+Alt (Alt
    // going down mid-drag): the handle follows the cursor, the drawn line stays where it was when Alt
    // went down, and child and grandchild shift rigidly with the free end. Each gesture is one undo step
    void PlasticMoveAltKeepsShapeCtrlMovesChainRigidly()
    {
        struct Restore { MyView *v; ~Restore() { v->SetTool(NOTOOL); } } restore{view};
        AddFrame();
        view->resize(800, 600);
        StickFigure *figure = CurrentStickFigure();
        StickData *stick = DrawStick(QPointF(200, 200), QPointF(200, 320));
        StickData *child = DrawStick(QPointF(200, 320), QPointF(260, 380));
        StickData *grandchild = DrawStick(QPointF(260, 380), QPointF(300, 380));
        QCOMPARE(grandchild->parent, child);
        view->SetTool(MANIPULATE);
        auto at = [this](QPointF scene) { return view->mapFromScene(scene); };
        auto cursor = [&](QPointF scene) { return view->mapToScene(at(scene)); }; // pixel-rounded
        auto move = [&](QPointF scene, Qt::KeyboardModifiers mods) {
            const QPoint p = at(scene);
            QMouseEvent ev(QEvent::MouseMove, QPointF(p), QPointF(view->viewport()->mapToGlobal(p)),
                           Qt::NoButton, Qt::LeftButton, mods);
            QApplication::sendEvent(view->viewport(), &ev);
        };
        auto near = [](QPointF a, QPointF b) { return QLineF(a, b).length() < 1e-3; };
        QSignalSpy pushes(view->undo_stack, &QUndoStack::indexChanged);

        // Alt on a LINE: ignored
        const QLineF grandchild_line = grandchild->my_line;
        QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::AltModifier, at(QPointF(200, 260)));
        QCOMPARE(CurrentFrame()->CurrentStick(), stick);
        move(QPointF(230, 330), Qt::AltModifier);
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::AltModifier, at(QPointF(230, 330)));
        QVERIFY(stick->local_xf.IsIdentity());
        QCOMPARE(stick->DrawnLine(), stick->my_line);
        QVERIFY(near(child->my_line.p1(), cursor(QPointF(230, 330))));
        QCOMPARE(grandchild->my_line, grandchild_line);
        QCOMPARE(pushes.count(), 1);

        // Ctrl, then Ctrl+Alt, on a TRAPEZOID
        stick->stick_type = StickData::TRAPEZOID;
        stick->img_angle = float(-qAtan2(stick->my_line.dx(), stick->my_line.dy()) * 180.0 / M_PI);
        stick->img_w_scale = 20;
        stick->img_h_scale = 10;
        const QLineF before_line = stick->my_line, child_line = child->my_line;
        // select it now: the tab switch to the new type has undo side effects of its own
        view->my_animation->UpdateSelection(stick);
        pushes.clear();
        QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::ControlModifier, at(QPointF(210, 250)));
        QCOMPARE(CurrentFrame()->CurrentStick(), stick);
        move(QPointF(250, 320), Qt::ControlModifier);
        QCOMPARE(stick->DrawnLine(), stick->my_line); // no Alt yet: the shape follows
        const QLineF drawn = stick->DrawnLine();
        move(QPointF(270, 360), Qt::ControlModifier | Qt::AltModifier);
        move(QPointF(290, 340), Qt::ControlModifier | Qt::AltModifier);
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::ControlModifier | Qt::AltModifier,
                            at(QPointF(290, 340)));
        QVERIFY2(near(stick->my_line.p2(), cursor(QPointF(290, 340))), "the handle did not follow the cursor");
        QVERIFY2(near(stick->DrawnLine().p1(), drawn.p1()) && near(stick->DrawnLine().p2(), drawn.p2()),
                 "the drawn shape moved");
        const QPointF shift = stick->my_line.p2() - before_line.p2();
        QVERIFY2(near(child->my_line.p1(), child_line.p1() + shift) && near(child->my_line.p2(), child_line.p2() + shift),
                 "the child did not shift rigidly");
        QVERIFY2(near(grandchild->my_line.p1(), grandchild_line.p1() + shift)
                 && near(grandchild->my_line.p2(), grandchild_line.p2() + shift),
                 "the grandchild did not shift rigidly");
        QCOMPARE(pushes.count(), 1);

        view->undo_stack->undo();
        figure = CurrentStickFigure(); // undo rebuilt the figure
        QCOMPARE(figure->stick_list[figure->stick_list.count() - 3]->my_line, before_line);
        QCOMPARE(figure->stick_list[figure->stick_list.count() - 2]->my_line, child_line);
        QVERIFY(figure->stick_list[figure->stick_list.count() - 3]->local_xf.IsIdentity());
    }

    // A frozen stick through real mouse events: its handles hide (unless "Frozen handles"), a drag
    // with select/clamp/plastic move/elongate/displace still selects it but moves nothing, its
    // unfrozen parent still rotates and carries it rigidly, and an undo restore keeps it frozen
    void FrozenStickResistsTheDragTools()
    {
        struct Restore {
            MyView *v;
            ~Restore() { v->SetTool(NOTOOL); StickGraphicsItem::show_frozen_handles = false; }
        } restore{view};
        AddFrame();
        view->resize(800, 600);
        StickData *parent = DrawStick(QPointF(300, 100), QPointF(300, 300));
        StickData *child = DrawStick(QPointF(300, 300), QPointF(420, 300));
        QCOMPARE(child->parent, parent);
        auto at = [this](QPointF scene) { return view->mapFromScene(scene); };
        // the FREEZE tool: a click on empty canvas freezes nothing, a click on the child freezes
        // it (one undo step), a second click changes nothing (no step)
        QSignalSpy pushes(view->undo_stack, &QUndoStack::indexChanged);
        view->SetTool(FREEZE);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(QPointF(600, 500)));
        QVERIFY(!child->frozen && !parent->frozen);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(QPointF(380, 300)));
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(QPointF(380, 300)));
        QVERIFY(child->frozen && !parent->frozen);
        QCOMPARE(pushes.count(), 1);
        // UNFREEZE, then FREEZE again
        view->SetTool(UNFREEZE);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(QPointF(380, 300)));
        QVERIFY(!child->frozen);
        QVERIFY(child->view->stick_handle[0]->isVisible());
        view->SetTool(FREEZE);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(QPointF(380, 300)));
        QVERIFY(child->frozen);
        QVERIFY(!child->view->stick_handle[0]->isVisible() && !child->view->stick_handle[1]->isVisible());
        QVERIFY(parent->view->stick_handle[1]->isVisible());
        StickGraphicsItem::show_frozen_handles = true;
        child->view->SyncHandleVisibility();
        QVERIFY(child->view->stick_handle[0]->isVisible() && child->view->stick_handle[1]->isVisible());
        StickGraphicsItem::show_frozen_handles = false;
        child->view->SyncHandleVisibility();

        auto drag = [&](QPointF from, QPointF to) {
            QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(from));
            for (int i = 1; i <= 4; i++) {
                const QPoint p = at(from + (to - from) * i / 4.0);
                QMouseEvent ev(QEvent::MouseMove, QPointF(p), QPointF(view->viewport()->mapToGlobal(p)),
                               Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
                QApplication::sendEvent(view->viewport(), &ev);
            }
            QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(to));
        };
        const QLineF child_line = child->my_line;
        // pressed on the child's free end: a stick end always wins over the selection box handles
        for (int t : { NOTOOL, CLAMP, MANIPULATE, ELONGATE, DISPLACE }) {
            view->SetTool(t);
            drag(QPointF(420, 300), QPointF(380, 380));
            QVERIFY2(CurrentFrame()->CurrentStick() == child, qPrintable(QString("tool %1 did not select").arg(t)));
            QVERIFY2(child->my_line == child_line, qPrintable(QString("tool %1 moved it").arg(t)));
            QVERIFY(child->local_xf.IsIdentity() && child->global_xf.IsIdentity());
        }

        // the parent (the master), pressed near its free end so it rotates instead of translating
        view->SetTool(NOTOOL);
        const QLineF parent_line = parent->my_line;
        drag(QPointF(300, 260), QPointF(380, 240));
        QVERIFY(parent->my_line != parent_line);
        QVERIFY(QLineF(child->my_line.p1(), parent->my_line.p2()).length() < 0.05); // float angles
        QVERIFY(qAbs(child->my_line.length() - child_line.length()) < 0.05);
        QVERIFY(child->my_line != child_line);

        view->undo_stack->undo(); // the parent drag: rebuilds the figure and its views
        StickData *restored = CurrentStickFigure()->stick_list.last();
        QVERIFY(restored->frozen);
        QVERIFY(restored->view && !restored->view->stick_handle[0]->isVisible());
    }

    // Group D bug 3: the scale tool must scale a MULTILINE's per-vertex thickness
    // (vertex_widths) along with its shape, and a POLYGON's outline pen. Replicates the
    // buffers mousePressEvent's SCALE case caches, then calls StickGraphicsItem::Scale().
    void ScaleToolScalesMultilineThicknessAndPolygonPen()
    {
        AddFrame();
        view->resize(800, 600);
        view->SetTool(DRAWMULTI);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(QPointF(100, 100)));
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(QPointF(180, 120)));
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(QPointF(300, 140)));
        QTest::keyClick(view, Qt::Key_Return);
        StickData *ml = CurrentStickFigure()->stick_list.last();
        QCOMPARE(ml->stick_type, (qint32)StickData::MULTILINE);
        QList<float> widths_before = ml->vertex_widths;
        QVERIFY(!widths_before.isEmpty());

        // as mousePressEvent's SCALE case does before a scale drag
        ml->view->scale_buffer = ml->my_line.length();
        ml->view->width_buffer = ml->pen.widthF();
        ml->view->Scale(2.0f);
        for (int i = 0; i < widths_before.count(); i++)
            QVERIFY2(qAbs(ml->vertex_widths[i] - widths_before[i] * 2.0f) < 0.01f,
                     "multiline vertex thickness did not scale");

        view->SetTool(NOTOOL);
        // POLYGON outline is data->pen, which Scale() already scaled before this fix
        view->SetTool(DRAWPOLY);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(QPointF(400, 100)));
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(QPointF(400, 200)));
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(QPointF(450, 150)));
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(QPointF(500, 250)));
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(QPointF(420, 300)));
        QTest::keyClick(view, Qt::Key_Return);
        StickData *pg = CurrentStickFigure()->stick_list.last();
        QCOMPARE(pg->stick_type, (qint32)StickData::POLYGON);
        float pen_before = pg->pen.widthF();
        pg->view->scale_buffer = pg->my_line.length();
        pg->view->width_buffer = pg->pen.widthF();
        pg->view->Scale(2.0f);
        QVERIFY2(qAbs(pg->pen.widthF() - pen_before * 2.0f) < 0.01f, "polygon outline pen did not scale");

        view->SetTool(NOTOOL);
    }

    // the placement offsets scale with the stick, also across the repeated calls of one drag
    void ScaleKeepsDrawingOnItsTransformOrigin()
    {
        StickData d;
        d.stick_type = StickData::FREEHAND;
        d.my_line = QLineF(0, 0, 0, 100);
        d.img_offset = QPointF(10, 20);
        d.local_xf.offset = QPointF(4, 6);
        d.global_xf.offset = QPointF(-8, 2);
        StickGraphicsItem item(&d);
        item.scale_buffer = 100;
        item.width_buffer = d.pen.widthF();
        item.Scale(3.0f);
        item.Scale(2.0f);
        QCOMPARE(d.img_offset, QPointF(20, 40));
        QCOMPARE(d.local_xf.offset, QPointF(8, 12));
        QCOMPARE(d.global_xf.offset, QPointF(-16, 4));
    }

    // multi-selection plumbing: selection set + center handle, global color change on
    // every selected figure without breaking the selection, and undo restoring both
    // the model AND the selection (tracked as row indices inside FrameUndoCommand)
    void MultiSelectionOperations()
    {
        AddFrame();
        DrawStick(QPointF(100, 100), QPointF(100, 200));
        StickFigure *fig_a = CurrentStickFigure();
        AddStick();
        DrawStick(QPointF(300, 100), QPointF(300, 200));
        StickFigure *fig_b = CurrentStickFigure();
        QVERIFY(fig_a != fig_b);

        view->SetMultiSelectionList(QList<StickFigure*>() << fig_a << fig_b);
        QVERIFY(view->MultiSelectionActive());
        QPointF center = view->MultiSelectionCenter();
        QVERIFY(QLineF(center, QPointF(200, 150)).length() < 0.01);

        QColor original = fig_a->stick_list[0]->pen.color();
        view->my_pen.setColor(Qt::red);
        view->SetGraphics(true, ATTRIBUTE_PENCOLOR);
        QCOMPARE(fig_a->stick_list[0]->pen.color(), QColor(Qt::red));
        QCOMPARE(fig_b->stick_list[0]->pen.color(), QColor(Qt::red));
        QVERIFY(view->MultiSelectionActive()); // l'operazione non rompe la selezione

        view->undo_stack->undo();
        // il frame è stato ricostruito: ripesca le figure per indice
        StickFigure *restored_a = CurrentFrame()->stick_figures[CurrentFrame()->stick_figures.count()-2];
        QCOMPARE(restored_a->stick_list[0]->pen.color(), original);
        QVERIFY(view->MultiSelectionActive()); // la selezione è tracciata dall'undo

        view->ClearMultiSelection();
        QVERIFY(!view->MultiSelectionActive());
        view->SetTool(NOTOOL);
    }

    // MyView::MoveStickFigureZ() on a multi-selection keeps the selected layers' relative order in
    // all four modes, and a one-step move does not let a selected layer pass one blocked at the edge
    void MultiSelectionLayerMovesKeepOrder()
    {
        AddFrame();
        DrawStick(QPointF(100, 100), QPointF(100, 200));
        for (int i = 1; i < 4; i++) {
            AddStick();
            DrawStick(QPointF(100 + 50 * i, 100), QPointF(100 + 50 * i, 200));
        }
        QList<StickFigure*> figures = CurrentFrame()->stick_figures;
        auto row = [](StickFigure *f) { return my_stick_figure_widget_list->row(f->linked_item); };
        std::sort(figures.begin(), figures.end(), [&](StickFigure *x, StickFigure *y) { return row(x) < row(y); });
        const int count = my_stick_figure_widget_list->count();
        QVERIFY(count >= 4);
        StickFigure *a = figures[1], *b = figures[2]; // two middle layers, a above b in row order
        auto move = [&](int increment, int mode) {
            view->SetMultiSelectionList(QList<StickFigure*>() << a << b);
            view->MoveStickFigureZ(increment, mode);
        };
        move(0, MODE_TOP);
        QCOMPARE(row(a), count - 2);
        QCOMPARE(row(b), count - 1);
        move(0, MODE_BOTTOM);
        QCOMPARE(row(a), 0);
        QCOMPARE(row(b), 1);
        move(-1, MODE_UP); // both against row 0: nothing moves, b does not pass a
        QCOMPARE(row(a), 0);
        QCOMPARE(row(b), 1);
        move(1, MODE_DOWN);
        QCOMPARE(row(a), 1);
        QCOMPARE(row(b), 2);
        view->ClearMultiSelection();
        view->SetTool(NOTOOL);
    }

    // the rectangle rubber band picks a figure when an end of one of its sticks is inside the
    // rectangle; a horizontal and a vertical stick (zero-height / zero-width extent) are caught too
    void RectangleBandCatchesStraightSticks()
    {
        AddFrame();
        view->resize(800, 600);
        view->stickfig_lasso = false;
        DrawStick(QPointF(100, 300), QPointF(200, 300));
        StickFigure *horizontal = CurrentStickFigure();
        AddStick();
        DrawStick(QPointF(300, 260), QPointF(300, 340));
        StickFigure *vertical = CurrentStickFigure();
        view->ClearMultiSelection();
        view->SetTool(NOTOOL);
        auto at = [this](QPointF p) { return view->mapFromScene(p); };
        QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(QPointF(50, 220)));
        QMouseEvent drag(QEvent::MouseMove, at(QPointF(350, 380)), view->viewport()->mapToGlobal(at(QPointF(350, 380))),
                         Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(view->viewport(), &drag);
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(QPointF(350, 380)));
        QVERIFY(view->MultiSelectionActive());
        QVERIFY(view->multi_selection.contains(horizontal));
        QVERIFY(view->multi_selection.contains(vertical));
        view->ClearMultiSelection();
        view->SetTool(NOTOOL);
    }

    // ============================= DRAW_IK (inverse kinematics) =============================
    // helper: a 3-stick straight chain master(100,100->100,200) -> child(->100,300) ->
    // grandchild(->100,400), each DrawStick() call's `from` matching the previous
    // stick's `to` so SelectOrigin() attaches it as a proper (non-stepchild) child
    void BuildIkChainFixture(StickData **master, StickData **child, StickData **grandchild)
    {
        AddFrame();
        *master = DrawStick(QPointF(100, 100), QPointF(100, 200));
        *child = DrawStick(QPointF(100, 200), QPointF(100, 300));
        *grandchild = DrawStick(QPointF(100, 300), QPointF(100, 400));
    }

    // commits master..grandchild as a chain without going through the 2-click UI flow;
    // sets the start role first, matching the real order (mousePressEvent's first
    // click sets IK_START before the second click calls CommitIkChain())
    void CommitIkChainFixture(StickData *master, StickData *grandchild)
    {
        master->ik_role = StickData::IK_START;
        CommitIkChain(master, grandchild);
    }

    // 2 real clicks: near the master's start handle, then on the grandchild — commits
    // a chain covering all 3 sticks with the roles the spec describes
    void DrawIkChainViaRealMouseEvents()
    {
        StickData *master, *child, *grandchild;
        BuildIkChainFixture(&master, &child, &grandchild);
        view->resize(800, 600);
        view->SetTool(DRAW_IK);

        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                          view->mapFromScene(QPointF(100, 100))); // master's start handle
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                          view->mapFromScene(QPointF(100, 350))); // somewhere on the grandchild segment

        QCOMPARE(master->ik_role, (qint32)StickData::IK_START);
        QCOMPARE(child->ik_role, (qint32)StickData::IK_NODE);
        QCOMPARE(grandchild->ik_role, (qint32)StickData::IK_TARGET_ON);
        QCOMPARE(master->ik_target, grandchild);
        QCOMPARE(grandchild->ik_start, master);
        QVERIFY(StickIsInActiveIkChain(child));

        view->SetTool(NOTOOL);
    }

    // an invalid second click (not a descendant of the pending start) leaves the
    // session open instead of committing garbage; a valid click afterward still works
    void DrawIkChainRejectsInvalidTargetThenAcceptsValid()
    {
        StickData *master, *child, *grandchild;
        BuildIkChainFixture(&master, &child, &grandchild);
        AddStick(); // uno stickfigure estraneo, per fornire un bersaglio non discendente
        StickData *unrelated = DrawStick(QPointF(400, 100), QPointF(400, 200));
        // DRAW_IK opera sempre su CurrentStickFigure() (stessa convenzione di
        // DRAWPOLY/DRAWMULTI): il secondo AddStick() l'ha spostata sullo stickfigure
        // estraneo, quindi va rimessa su quello della catena prima di usare il tool
        view->my_animation->UpdateSelection(master);
        view->resize(800, 600);
        view->SetTool(DRAW_IK);

        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                          view->mapFromScene(QPointF(100, 100)));
        QCOMPARE(master->ik_role, (qint32)StickData::IK_START);

        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                          view->mapFromScene(QPointF(400, 150))); // stick estraneo: non valido
        QCOMPARE(unrelated->ik_role, (qint32)StickData::IK_NONE);
        QCOMPARE(master->ik_target, static_cast<StickData*>(nullptr)); // sessione ancora aperta

        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                          view->mapFromScene(QPointF(100, 350))); // ora un click valido
        QCOMPARE(grandchild->ik_role, (qint32)StickData::IK_TARGET_ON);
        QCOMPARE(master->ik_target, grandchild);

        view->SetTool(NOTOOL);
    }

    // Esc mid-creation reverts the pending start back to IK_NONE (spec)
    void DrawIkChainEscapeAbortsAndRevertsStart()
    {
        StickData *master, *child, *grandchild;
        BuildIkChainFixture(&master, &child, &grandchild);
        Q_UNUSED(child); Q_UNUSED(grandchild);
        view->resize(800, 600);
        view->SetTool(DRAW_IK);

        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                          view->mapFromScene(QPointF(100, 100)));
        QCOMPARE(master->ik_role, (qint32)StickData::IK_START);

        QTest::keyClick(view, Qt::Key_Escape);
        QCOMPARE(master->ik_role, (qint32)StickData::IK_NONE);

        view->SetTool(NOTOOL);
    }

    // clicking an existing target toggles it, Alt+click clears the whole chain
    void DrawIkChainToggleAndClear()
    {
        StickData *master, *child, *grandchild;
        BuildIkChainFixture(&master, &child, &grandchild);
        view->resize(800, 600);
        view->SetTool(DRAW_IK);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                          view->mapFromScene(QPointF(100, 100)));
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                          view->mapFromScene(QPointF(100, 350)));
        QCOMPARE(grandchild->ik_role, (qint32)StickData::IK_TARGET_ON);

        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                          view->mapFromScene(QPointF(100, 400))); // sul target handle: toggle
        QCOMPARE(grandchild->ik_role, (qint32)StickData::IK_TARGET_OFF);
        QVERIFY(!StickIsInActiveIkChain(master));

        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                          view->mapFromScene(QPointF(100, 400))); // di nuovo: riaccende
        QCOMPARE(grandchild->ik_role, (qint32)StickData::IK_TARGET_ON);

        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::AltModifier,
                          view->mapFromScene(QPointF(100, 400))); // Alt+click: cancella la catena
        QCOMPARE(master->ik_role, (qint32)StickData::IK_NONE);
        QCOMPARE(child->ik_role, (qint32)StickData::IK_NONE);
        QCOMPARE(grandchild->ik_role, (qint32)StickData::IK_NONE);

        view->SetTool(NOTOOL);
    }

    // A limb whose sticks are stepchildren by INHERITANCE (they branch off the master's
    // origin, so EndDrawing() propagates stepchild=true down the whole subtree) but are
    // geometrically continuous (each p1 sits on its parent's p2) must still allow an IK
    // target. The old continuity test keyed on the stepchild FLAG and rejected every such
    // node, so on a real articulated figure "you cannot click any node to be the target"
    // (Group D follow-up). FindIkTargetCandidate now compares the real joints instead.
    void IkTargetSelectableOnContinuousStepchildLimb()
    {
        AddFrame();
        StickFigure *fig = CurrentStickFigure();
        qDeleteAll(fig->stick_list);
        fig->stick_list.clear();

        StickData *master = new StickData();
        master->stick_type = StickData::LINE;
        master->my_line = QLineF(100, 100, 100, 200);
        master->parent = nullptr; master->stepchild = false;

        StickData *thigh = new StickData();   // branches from the master's ORIGIN -> stepchild
        thigh->stick_type = StickData::LINE;
        thigh->my_line = QLineF(100, 100, 250, 100);
        thigh->parent = master; thigh->stepchild = true;

        StickData *shin = new StickData();    // continuation of thigh (p1 exactly on thigh's p2)
        shin->stick_type = StickData::LINE;
        shin->my_line = QLineF(250, 100, 400, 100);
        shin->parent = thigh; shin->stepchild = true; // inherited flag, but geometrically continuous

        master->children << thigh << shin; // children is flattened (all descendants)
        thigh->children << shin;
        fig->stick_list << master << thigh << shin;
        fig->master_stick = master;
        fig->current_stick = master;

        view->resize(800, 600);
        view->SetTool(DRAW_IK);
        // first click at the shared origin (100,100): master.p1 and thigh.p1 coincide, the
        // tie-break prefers the stepchild so the chain can start at the limb root
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                          view->mapFromScene(QPointF(100, 100)));
        QCOMPARE(thigh->ik_role, (qint32)StickData::IK_START);
        // second click on the shin segment: it must commit as the target
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                          view->mapFromScene(QPointF(325, 100)));
        QCOMPARE(shin->ik_role, (qint32)StickData::IK_TARGET_ON);
        QCOMPARE(thigh->ik_target, shin);

        view->SetTool(NOTOOL);
    }

    // Two stepchild limbs share the master's origin, so the first click cannot tell which
    // limb the user means (the old tie-break picked one arbitrarily and the target on the
    // OTHER limb was then unreachable — "can't select the target when a branch sits at the
    // next stick", Group D follow-up). The start must be re-derived from the target's
    // branch on the second click.
    void IkStartResolvesToTargetsBranchAtSharedOrigin()
    {
        AddFrame();
        StickFigure *fig = CurrentStickFigure();
        qDeleteAll(fig->stick_list); fig->stick_list.clear();
        auto mk = [&](QLineF l, StickData *par, bool sc){
            StickData *s = new StickData(); s->stick_type = StickData::LINE; s->my_line = l; s->parent = par; s->stepchild = sc;
            return s; };
        StickData *M   = mk(QLineF(100,100,100,300), nullptr, false);
        StickData *L1a = mk(QLineF(100,100, 50,150),  M, true);   // limb 1 (would win the old tie-break)
        StickData *L1b = mk(QLineF( 50,150, 20,200),  L1a, true);
        StickData *L2a = mk(QLineF(100,100,150,150),  M, true);   // limb 2 (the user's target is here)
        StickData *L2b = mk(QLineF(150,150,180,200),  L2a, true);
        M->children << L1a << L1b << L2a << L2b; L1a->children << L1b; L2a->children << L2b;
        fig->stick_list << M << L1a << L1b << L2a << L2b;
        fig->master_stick = M; fig->current_stick = M;

        view->resize(800,600); view->SetTool(DRAW_IK);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(QPointF(100,100)));
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(QPointF(165,175)));
        QCOMPARE(L2b->ik_role, (qint32)StickData::IK_TARGET_ON); // the clicked limb's tip is the target
        QVERIFY(L2a->IsIkStart());                                // start re-derived onto limb 2's root (drawn bent: reversed side)
        QCOMPARE(L1a->ik_role, (qint32)StickData::IK_NONE);      // provisional start on limb 1 was released
        view->SetTool(NOTOOL);
    }

    // a plain continuous chain with a branch hanging off a MIDDLE stick must still let the
    // target past the branch be selected (a mid-chain branch does not break the parent line)
    void IkTargetSelectableAcrossMidChainBranch()
    {
        AddFrame();
        StickFigure *fig = CurrentStickFigure();
        qDeleteAll(fig->stick_list); fig->stick_list.clear();
        auto mk = [&](QLineF l, StickData *par){
            StickData *s = new StickData(); s->stick_type = StickData::LINE; s->my_line = l; s->parent = par; s->stepchild = false;
            return s; };
        StickData *M = mk(QLineF(100,100,100,200), nullptr);
        StickData *A = mk(QLineF(100,200,100,300), M);
        StickData *C = mk(QLineF(100,300,200,300), A); // branch off A's endpoint
        StickData *B = mk(QLineF(100,300,100,400), A); // chain continues from A's endpoint
        StickData *T = mk(QLineF(100,400,100,500), B);
        M->children << A << C << B << T; A->children << C << B << T; B->children << T;
        fig->stick_list << M << A << C << B << T;
        fig->master_stick = M; fig->current_stick = M;

        view->resize(800,600); view->SetTool(DRAW_IK);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(QPointF(100,100)));
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(QPointF(100,450)));
        QCOMPARE(T->ik_role, (qint32)StickData::IK_TARGET_ON);
        QCOMPARE(M->ik_role, (qint32)StickData::IK_START);
        view->SetTool(NOTOOL);
    }

    // FABRIK on a stepchild chain whose TARGET is not the chain end: the continuation after
    // the target (attached to the target's free end P2, but flagged stepchild by inheritance)
    // must follow the target's P2, not its P1. The old flag-based delta moved it by the P1
    // (origin) delta, so it trailed the previous stick with an offset (Group D follow-up).
    void SolveIkChainDragsPostTargetContinuationByFreeEnd()
    {
        AddFrame();
        StickFigure *fig = CurrentStickFigure();
        qDeleteAll(fig->stick_list); fig->stick_list.clear();
        auto mk = [&](QLineF l, StickData *par, bool sc){
            StickData *s = new StickData(); s->stick_type = StickData::LINE; s->my_line = l; s->parent = par; s->stepchild = sc;
            return s; };
        StickData *thigh = mk(QLineF(100,100,200,100), nullptr, false); // start/anchor
        StickData *shin  = mk(QLineF(200,100,300,100), thigh, true);    // node
        StickData *foot  = mk(QLineF(300,100,400,100), shin,  true);    // target
        StickData *toe   = mk(QLineF(400,100,450,100), foot,  true);    // continuation AFTER the target
        thigh->children << shin << foot << toe; shin->children << foot << toe; foot->children << toe;
        fig->stick_list << thigh << shin << foot << toe;
        fig->master_stick = thigh; fig->current_stick = thigh;

        thigh->ik_role = StickData::IK_START;
        CommitIkChain(thigh, foot);
        QCOMPARE(foot->ik_role, (qint32)StickData::IK_TARGET_ON);

        SolveIkChain(thigh, QPointF(300, 250)); // pull the target out of line: the chain bends
        // the continuation stays welded to the target's free end (no offset)
        QVERIFY2(QLineF(toe->my_line.p1(), foot->my_line.p2()).length() < 0.5,
                 "post-target continuation trailed the previous stick instead of the target's P2");
    }

    // clicking near the SECOND-LAST stick's end handle (the joint it shares with the last
    // stick) must target the second-last, not snap to the last. Target selection ranks by
    // the endpoint handle (P2), so the stick whose free end is nearest the click wins even
    // when the click also grazes the last stick's segment (Group D follow-up, adjustment 3).
    void IkTargetPicksStickByEndHandleNotSegment()
    {
        AddFrame();
        StickFigure *fig = CurrentStickFigure();
        qDeleteAll(fig->stick_list); fig->stick_list.clear();
        auto mk = [&](QLineF l, StickData *par, bool sc){
            StickData *s = new StickData(); s->stick_type = StickData::LINE; s->my_line = l; s->parent = par; s->stepchild = sc;
            return s; };
        StickData *thigh = mk(QLineF(100,100,200,100), nullptr, false); // master/start
        StickData *shin  = mk(QLineF(200,100,300,100), thigh, true);
        StickData *foot  = mk(QLineF(300,100,400,100), shin,  true);    // second-last (desired target)
        StickData *toe   = mk(QLineF(400,100,500,100), foot,  true);    // last
        thigh->children << shin << foot << toe; shin->children << foot << toe; foot->children << toe;
        fig->stick_list << thigh << shin << foot << toe;
        fig->master_stick = thigh; fig->current_stick = thigh;

        view->resize(800, 600);
        view->SetTool(DRAW_IK);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(QPointF(100,100)));
        // click just past foot's end handle (400,100): grazes toe's segment, but foot's P2 is nearest
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(QPointF(405,100)));
        QCOMPARE(foot->ik_role, (qint32)StickData::IK_TARGET_ON); // second-last chosen
        QCOMPARE(toe->ik_role,  (qint32)StickData::IK_NONE);      // last NOT snapped to
        view->SetTool(NOTOOL);
    }

    // Dragging the MASTER's end rotates only what hangs off its P2: the stepchild limbs
    // hang off its origin, which is also the pivot, so they stay put and still attached.
    // (Reverses an earlier "Bug 1" fix that rotated the whole figure, by user request.)
    // Also pins that SetMaster() on the current master, with both children and
    // stepchildren (its early-return branch), leaves the origin handle green.
    void MasterDragRotatesStepchildChain()
    {
        AddFrame();
        StickData *master = DrawStick(QPointF(100,100), QPointF(100,200));
        StickData *child  = DrawStick(QPointF(100,200), QPointF(100,300)); // direct child
        StickData *step   = DrawStick(QPointF(100,100), QPointF(200,100)); // stepchild off master origin
        QVERIFY(step->stepchild);
        float step_a0 = step->my_line.angle(), child_a0 = child->my_line.angle();
        view->resize(800,600);
        view->SetTool(NOTOOL);
        QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(QPointF(100,180)));
        QTest::mouseMove(view->viewport(),  view->mapFromScene(QPointF(100,180))); // latch startingAngle
        QTest::mouseMove(view->viewport(),  view->mapFromScene(QPointF(220,220))); // rotate (closer to p2)
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(QPointF(220,220)));
        QVERIFY2(qAbs(child->my_line.angle() - child_a0) > 1.0, "test setup: master drag did not rotate at all");
        QVERIFY2(qAbs(step->my_line.angle()  - step_a0)  < 0.01, "stepchild limb rotated with the master-drag");
        QVERIFY(QLineF(step->my_line.p1(), master->my_line.p1()).length() < 0.01);
        view->grab(); // paint() derives the handle colour from the tree
        QCOMPARE(master->view->stick_handle[0]->brush().color(), QColor(Qt::green));
        QCOMPARE(step->view->stick_handle[0]->brush().color(), QColor(Qt::red));
        CurrentStickFigure()->SetMaster(master);
        QCOMPARE(master->view->stick_handle[0]->brush().color(), QColor(Qt::green));
        view->SetTool(NOTOOL);
    }

    // MyView::ConvertStick(): ends, IK role and pen survive; what only the old type means
    // (a MULTILINE's interior vertices, a POLYGON's outline) is dropped; the new type is
    // seeded (a POLYGON's diamond passes through both ends); the whole thing is one undo step.
    void ConvertStickKeepsEndsIkAndPaintDropsOldTypeData()
    {
        AddFrame();
        DrawStick(QPointF(100,100), QPointF(100,200));
        StickData *s = DrawStick(QPointF(100,200), QPointF(200,300));
        s->stick_type = StickData::MULTILINE;
        s->polygon_points << QPointF(0.3, 0.5);
        s->vertex_widths << 3 << 3 << 3;
        s->pen = QPen(QColor(10,20,30), 7);
        s->ik_role = StickData::IK_NODE;
        const QLineF line = s->my_line;

        view->ConvertStick(s, StickData::POLYGON);
        QCOMPARE(s->stick_type, (qint32)StickData::POLYGON);
        QCOMPARE(s->my_line, line);
        QCOMPARE(s->pen.color(), QColor(10,20,30));
        QCOMPARE(s->pen.widthF(), 7.0);
        QCOMPARE(s->ik_role, (qint32)StickData::IK_NODE);
        QVERIFY(s->vertex_widths.isEmpty());
        QCOMPARE(s->polygon_points.count(), 4);
        QVERIFY(QLineF(s->PolygonTransform().map(s->polygon_points[0]), line.p1()).length() < 0.01);
        QVERIFY(QLineF(s->PolygonTransform().map(s->polygon_points[2]), line.p2()).length() < 0.01);

        view->ConvertStick(s, StickData::MULTILINE);
        QVERIFY(s->polygon_points.isEmpty()); // the polygon's outline is gone
        QCOMPARE(s->vertex_widths.count(), 2);
        QCOMPARE(s->my_line, line);

        view->undo_stack->undo();
        QCOMPARE(CurrentStickFigure()->stick_list.last()->stick_type, (qint32)StickData::POLYGON);
    }

    // ConvertStick() keeps what is drawn for two pairs (spec). IMAGE -> FREEHAND: the picture is the
    // drawing's one layer, in place and editable in the draw session. FREEHAND -> IMAGE: the drawing
    // is the picture (no file asked), in place. LINE / POLYGON -> VECTOR: one shape layer with the
    // stick's paint tracing the same outline, a rounded polygon corner included (measured on screen,
    // so a non-uniform Stick Transform must not bend it).
    void ConvertStickKeepsPixelsAndOutlines()
    {
        AddFrame();
        view->resize(800, 600);
        auto render = [](StickData *live){ // a clone: a second view must not wrap the live record
            StickData *copy = live->Clone();
            const QImage shot = RenderFreehand(copy);
            delete copy;
            return shot;
        };
        auto red = [](QRgb px){ return qAlpha(px) > 200 && qRed(px) > 200 && qGreen(px) < 60 && qBlue(px) < 60; };

        StickData *s = DrawStick(QPointF(100, 60), QPointF(100, 160));
        QImage picture(40, 40, QImage::Format_ARGB32_Premultiplied);
        picture.fill(Qt::red);
        view->ConvertStick(s, StickData::IMAGE, picture, "red.png");
        QTransform place = s->ShapeFrame(); // where paint() centres the 100 x 100 picture
        place.rotate(s->img_angle_offset);
        place.translate(s->img_offset.x(), s->img_offset.y());
        const QPointF inside = place.map(QPointF(-30, -30)), outside = place.map(QPointF(-30, 70));
        const QImage before = render(s);
        QVERIFY(red(before.pixel(inside.toPoint())));
        QVERIFY(!red(before.pixel(outside.toPoint())));

        view->ConvertStick(s, StickData::FREEHAND);
        QVERIFY(view->draw_mode);
        QCOMPARE(s->freehand_layers.size(), 1);
        const FreehandLayer layer = s->freehand_layers.at(0);
        auto layer_px = [this, &layer](const QPointF &scene){
            const QPoint px = view->SceneToCanvas(scene).toPoint() - layer.origin;
            return layer.image.valid(px) ? layer.image.pixel(px) : QRgb(0);
        };
        QVERIFY(red(layer_px(inside)));
        QCOMPARE(qAlpha(layer_px(outside)), 0);

        view->ConvertStick(s, StickData::IMAGE); // no image passed: the drawing is the picture
        QVERIFY(!view->draw_mode);
        QCOMPARE(s->stick_type, (qint32)StickData::IMAGE);
        QVERIFY(s->freehand_layers.isEmpty());
        QCOMPARE(s->stick_img_list.size(), 1);
        const QImage after = render(s);
        QVERIFY(red(after.pixel(inside.toPoint())));
        QVERIFY(!red(after.pixel(outside.toPoint())));
        QVERIFY(DifferingPixels(after, before) <= 500); // the edge ring at most: nothing moved
        view->ConvertStick(s, StickData::LINE); // AnimationFileWritesEachDistinctImageOnce checks every IMAGE

        StickData *line = DrawStick(QPointF(300, 100), QPointF(400, 180));
        line->pen = QPen(Qt::blue, 5);
        const QLineF drawn = line->DrawnLine();
        view->ConvertStick(line, StickData::VECTOR);
        QCOMPARE(line->vector_shapes.size(), 1);
        const VectorShape stroke = line->vector_shapes.at(0);
        QVERIFY(!stroke.closed);
        QCOMPARE(stroke.nodes.size(), 2);
        QCOMPARE(stroke.pen, QPen(Qt::blue, 5));
        QCOMPARE(stroke.brush.style(), Qt::NoBrush);
        const QPainterPath traced_line = VectorPath(stroke, line->PolygonTransform());
        QVERIFY(QLineF(traced_line.elementAt(0), drawn.p1()).length() < 0.01);
        QVERIFY(QLineF(traced_line.elementAt(1), drawn.p2()).length() < 0.01);
        QCOMPARE(view->my_animation->CurrentVectorShape(line), 0);

        StickData *poly = DrawStick(QPointF(500, 100), QPointF(500, 200));
        view->ConvertStick(poly, StickData::POLYGON); // the diamond through both ends
        poly->vertex_curvatures = { 0, 0.8f, 0, 0 };   // one rounded corner
        poly->local_xf.scale = QPointF(2, 1);
        poly->brush = QBrush(Qt::green);
        QPolygonF verts;
        for (const QPointF &pt : poly->polygon_points)
            verts << poly->PolygonTransform().map(pt);
        const QPainterPath outline = CurvedPath(verts, poly->vertex_curvatures, true); // what paint() fills
        view->ConvertStick(poly, StickData::VECTOR);
        QCOMPARE(poly->vector_shapes.size(), 1);
        const VectorShape shape = poly->vector_shapes.at(0);
        QVERIFY(shape.closed);
        QCOMPARE(shape.nodes.size(), 5); // the rounded corner is two anchors
        QCOMPARE(shape.brush, QBrush(Qt::green));
        const QPainterPath traced = VectorPath(shape, poly->PolygonTransform());
        QCOMPARE(traced.elementCount(), outline.elementCount());
        for (int i = 0; i < outline.elementCount(); i++)
            QVERIFY2(QLineF(traced.elementAt(i), outline.elementAt(i)).length() < 0.01, qPrintable(QString::number(i)));
    }

    // ConvertStick() FREEHAND -> VECTOR traces the drawing, one unstroked shape per colour, largest
    // first, holes kept (the bridge cut encloses nothing); TEXT -> VECTOR fills each glyph's outline,
    // its counter staying a hole. The text half needs fonts (skipped offscreen).
    void ConvertTextAndFreehandToVector()
    {
        AddFrame();
        view->resize(800, 600);
        StickData *s = DrawStick(QPointF(100, 60), QPointF(100, 160));
        QImage picture(40, 40, QImage::Format_ARGB32_Premultiplied);
        picture.fill(Qt::transparent);
        QPainter p(&picture);
        p.fillRect(0, 0, 20, 20, Qt::red);
        p.setCompositionMode(QPainter::CompositionMode_Clear);
        p.fillRect(6, 6, 8, 8, Qt::transparent); // the ring's hole
        p.setCompositionMode(QPainter::CompositionMode_SourceOver);
        p.fillRect(26, 26, 10, 10, Qt::blue);
        p.end();
        view->ConvertStick(s, StickData::IMAGE, picture, "ring.png");
        QTransform place = s->ShapeFrame(); // paint() centres the picture at 100 x 100: 2.5 per pixel
        place.rotate(s->img_angle_offset);
        place.translate(s->img_offset.x(), s->img_offset.y());
        auto scene = [&](qreal x, qreal y){ return place.map(QPointF(x * 2.5 - 50, y * 2.5 - 50)); };
        const QPointF ring = scene(3, 3), hole = scene(10, 10), square = scene(31, 31), empty = scene(38, 2);
        view->ConvertStick(s, StickData::FREEHAND); // resampled onto the drawing grid, same place

        view->ConvertStick(s, StickData::VECTOR);
        QCOMPARE(s->vector_shapes.size(), 2);
        const VectorShape red = s->vector_shapes.at(0), blue = s->vector_shapes.at(1);
        QCOMPARE(red.brush.color(), QColor(Qt::red));
        QCOMPARE(blue.brush.color(), QColor(Qt::blue));
        QCOMPARE(red.pen.style(), Qt::NoPen);
        QVERIFY(red.closed && blue.closed);
        const QPainterPath red_path = VectorPath(red, s->PolygonTransform());
        const QPainterPath blue_path = VectorPath(blue, s->PolygonTransform());
        QVERIFY(red_path.contains(ring));
        QVERIFY(!red_path.contains(hole));
        QVERIFY(!red_path.contains(square) && !red_path.contains(empty));
        QVERIFY(blue_path.contains(square));
        QVERIFY(!blue_path.contains(ring) && !blue_path.contains(hole));

        if (QFontDatabase::families().isEmpty())
            QSKIP("no fonts on this platform (offscreen QPA): the TEXT half needs a font");
        StickData *t = DrawStick(QPointF(300, 100), QPointF(500, 100));
        view->ConvertStick(t, StickData::TEXT, QImage(), QString(), "O");
        t->text_font.setPointSize(48);
        t->pen = QPen(Qt::darkGreen, 2);
        const QList<QPainterPath> glyphs = TextGlyphOutlines(t);
        QCOMPARE(glyphs.size(), 1);
        QPainterPath glyph = glyphs.at(0);
        glyph.setFillRule(Qt::WindingFill); // as the text is painted
        view->ConvertStick(t, StickData::VECTOR);
        QCOMPARE(t->vector_shapes.size(), 1);
        const VectorShape letter = t->vector_shapes.at(0);
        QCOMPARE(letter.brush.color(), QColor(Qt::darkGreen));
        const QPainterPath traced = VectorPath(letter, t->PolygonTransform());
        const QRectF box = glyph.boundingRect();
        QVERIFY(!traced.contains(box.center())); // the counter of the O
        int inside = 0, differ = 0;
        for (int i = 0; i <= 40; i++)
            for (int j = 0; j <= 40; j++) {
                const QPointF pt(box.left() + box.width() * i / 40, box.top() + box.height() * j / 40);
                inside += glyph.contains(pt);
                differ += glyph.contains(pt) != traced.contains(pt);
            }
        QVERIFY(inside > 100);
        QVERIFY2(differ * 100 < inside, qPrintable(QString("%1 of %2 differ").arg(differ).arg(inside)));
    }

    // A band that encloses nothing clears the selection (CurrentStickFigure() == nullptr). It
    // must clear the layer list's CURRENT row too, not just its selected rows: the list selects
    // through currentItemChanged (Widget::on_stickLayerView_currentItemChanged), which Qt does
    // not emit when the clicked row is already current — so the deselected figure could not be
    // reselected from the list, and the draw tools then reported "no stickfigure layer present".
    // A click on a row is setCurrentItem(row) inside QListWidget; that must now be a change.
    void LayerRowReselectsAfterBandDeselect()
    {
        AddFrame();
        StickFigure *figure = CurrentStickFigure();
        QVERIFY(figure != nullptr && figure->linked_item != nullptr);
        my_stick_figure_widget_list->setCurrentItem(figure->linked_item);

        view->ApplyBandSelection({});
        QVERIFY(CurrentStickFigure() == nullptr);

        QSignalSpy changed(my_stick_figure_widget_list, &QListWidget::currentItemChanged);
        my_stick_figure_widget_list->setCurrentItem(figure->linked_item); // the user's click
        QCOMPARE(changed.count(), 1);

        view->my_animation->UpdateSelection(figure); // what the slot does; later slots expect one
    }

    // A MULTILINE turning sharper than 90° into a LONGER segment: the old outline offset each
    // vertex along the normal of the prev->next chord, which here points backwards, so the band
    // flipped at the corner and pinched to nothing mid-segment ("twists on itself"). Probes 5 px
    // either side of each segment's centre (half width 8) must be painted, and a point outside
    // the band must not, so a render that floods everything cannot pass.
    void MultilineSharpTurnKeepsAFullWidthBand()
    {
        StickData m;
        m.stick_type = StickData::MULTILINE;
        m.my_line = QLineF(200, 200, 100, 260); // P1 -> P2; the corner (300,200) is interior
        m.vertex_widths << 16 << 16 << 16;
        m.vertex_curvatures << 0 << 0 << 0;
        m.pen = QPen(Qt::black, 16, Qt::SolidLine, Qt::FlatCap);
        QGraphicsScene render_scene;
        render_scene.setSceneRect(0, 0, 400, 400);
        StickGraphicsItem *item = new StickGraphicsItem(&m); // la scena possiede la view
        render_scene.addItem(item);
        // after the view exists, so the local frame is whatever angle it settled on
        m.polygon_points << m.PolygonTransform().inverted().map(QPointF(300, 200));
        item->Refresh(0);
        QImage img(400, 400, QImage::Format_ARGB32);
        img.fill(Qt::white);
        QPainter painter(&img);
        render_scene.render(&painter, QRectF(0, 0, 400, 400), QRectF(0, 0, 400, 400));
        painter.end();
        auto painted = [&img](int x, int y){ return img.pixelColor(x, y) != QColor(Qt::white); };
        QVERIFY2(painted(250, 195) && painted(250, 205), "first segment pinched: the band twisted");
        QVERIFY2(painted(198, 224) && painted(202, 236), "second segment is not full width");
        QVERIFY(!painted(250, 180)); // outside the band
    }

    // MULTILINE branch topology at the data level: removing a fork vertex reattaches its
    // children to its parent; removing an endpoint of a one-edge main line hands that end to
    // another vertex (both ends would otherwise land on the same one); the parent list
    // survives the stream — also for a record read from an older version and saved again —
    // and an invalid (cyclic / out-of-range) list reads as the plain chain
    void MultilineBranchTopologyEdits()
    {
        StickData fork, no_p2, no_p1; // prima della scena: le view vanno distrutte per prime
        QGraphicsScene render_scene;
        auto setup = [&render_scene](StickData &m, QPointF p1, QPointF p2) {
            m.stick_type = StickData::MULTILINE;
            m.my_line = QLineF(p1, p2);
            m.vertex_widths << 4 << 4;
            m.vertex_curvatures << 0 << 0;
            StickGraphicsItem *item = new StickGraphicsItem(&m); // la scena possiede la view
            render_scene.addItem(item);
            return item;
        };
        auto index_of = [](const QPolygonF &v, QPointF p) {
            for (int i = 0; i < v.count(); i++)
                if (QLineF(v[i], p).length() < 0.01) return i;
            return -1;
        };

        // P1(0,0) - J(100,0) - P2(200,0), branch J - B(100,100)
        StickGraphicsItem *f = setup(fork, QPointF(0, 0), QPointF(100, 0));
        QVERIFY(f->AppendMultilineVertex(QPointF(200, 0)));
        QCOMPARE(f->BranchMultilineVertex(1, QPointF(100, 100)), 2);
        QCOMPARE(f->BranchMultilineVertex(3, QPointF(0, 50)), -1); // P2 grows through AppendMultilineVertex
        QCOMPARE(fork.MultilineParents(), (QList<qint32>{-1, 0, 1, 1}));
        QVERIFY(QLineF(fork.my_line.p2(), QPointF(200, 0)).length() < 0.01);
        // splitting the branch edge keeps the branch hanging from J
        QCOMPARE(f->NearestEdgeInsertIndex(QPointF(102, 50)), 2);
        QVERIFY(f->AddPolygonPoint(QPointF(100, 50), 2));
        QCOMPARE(fork.MultilineParents(), (QList<qint32>{-1, 0, 1, 2, 1}));
        // removing a branch vertex takes the rest of its branch along
        QVERIFY(f->DeletePolygonPoint(2));
        QCOMPARE(fork.MultilineParents(), (QList<qint32>{-1, 0, 1}));
        QCOMPARE(index_of(f->SceneVertices(), QPointF(100, 100)), -1);
        QCOMPARE(f->BranchMultilineVertex(1, QPointF(100, 100)), 2); // back to the fork
        QCOMPARE(fork.MultilineParents(), (QList<qint32>{-1, 0, 1, 1}));

        // stream round trip; a v6 record has no parents on the wire, but once read it is a
        // current record and a re-save keeps the branch
        QByteArray bytes;
        { QDataStream out(&bytes, QIODevice::WriteOnly); out << fork; }
        StickData loaded;
        { QDataStream in(&bytes, QIODevice::ReadOnly); in >> loaded; }
        QCOMPARE(loaded.vertex_parents, fork.vertex_parents);
        StickData old_record;
        old_record.CopyFrom(fork);
        old_record.version = 6;
        QByteArray old_bytes;
        { QDataStream out(&old_bytes, QIODevice::WriteOnly); out << old_record; }
        StickData old_loaded;
        { QDataStream in(&old_bytes, QIODevice::ReadOnly); in >> old_loaded; }
        QVERIFY(old_loaded.vertex_parents.isEmpty());
        QCOMPARE(old_loaded.polygon_points.count(), fork.polygon_points.count());
        QCOMPARE(old_loaded.version, StickData::CURRENT_VERSION);
        old_loaded.vertex_parents = fork.vertex_parents; // branched after loading
        QByteArray resaved;
        { QDataStream out(&resaved, QIODevice::WriteOnly); out << old_loaded; }
        StickData reloaded;
        { QDataStream in(&resaved, QIODevice::ReadOnly); in >> reloaded; }
        QCOMPARE(reloaded.vertex_parents, fork.vertex_parents);

        // removing the fork vertex J: the branch starting there goes too, and the main line
        // closes up over J (P2 now hangs from P1)
        QVERIFY(f->DeletePolygonPoint(1));
        QPolygonF v = f->SceneVertices();
        QCOMPARE(v.count(), 2);
        QCOMPARE(index_of(v, QPointF(100, 100)), -1);
        QVERIFY(QLineF(fork.my_line.p1(), QPointF(0, 0)).length() < 0.01);
        QVERIFY(QLineF(fork.my_line.p2(), QPointF(200, 0)).length() < 0.01);

        // one-edge main line P1(0,0)-P2(100,0) with a branch P1-B(0,100): removing P2 makes
        // the branch tip the new P2...
        StickGraphicsItem *s2 = setup(no_p2, QPointF(0, 0), QPointF(100, 0));
        QCOMPARE(s2->BranchMultilineVertex(0, QPointF(0, 100)), 1);
        QVERIFY(s2->DeletePolygonPoint(2));
        QCOMPARE(s2->SceneVertices().count(), 2);
        QVERIFY(QLineF(no_p2.my_line.p1(), QPointF(0, 0)).length() < 0.01);
        QVERIFY(QLineF(no_p2.my_line.p2(), QPointF(0, 100)).length() < 0.01);
        // ...while removing P1 would take its branch along and leave P2 alone: refused,
        // nothing changes (MyView then deletes the whole stick)
        StickGraphicsItem *s1 = setup(no_p1, QPointF(0, 0), QPointF(100, 0));
        QCOMPARE(s1->BranchMultilineVertex(0, QPointF(0, 100)), 1);
        QVERIFY(!s1->DeletePolygonPoint(0));
        QCOMPARE(s1->SceneVertices().count(), 3);
        // a branch of a branch goes with its origin: P1-J-P2, J-B1-B2, B1-C
        QVERIFY(s1->AppendMultilineVertex(QPointF(200, 0)));      // P1(0,0) B(0,100) J(100,0) P2(200,0)
        int b1 = s1->BranchMultilineVertex(2, QPointF(100, 100));
        int b2 = s1->BranchMultilineVertex(b1, QPointF(100, 200));
        s1->BranchMultilineVertex(b1, QPointF(150, 100));
        QCOMPARE(s1->SceneVertices().count(), 7);
        QVERIFY(s1->DeletePolygonPoint(b1));
        v = s1->SceneVertices();
        QCOMPARE(v.count(), 4);
        for (QPointF gone : {QPointF(100, 100), QPointF(100, 200), QPointF(150, 100)})
            QCOMPARE(index_of(v, gone), -1);
        Q_UNUSED(b2);

        // an invalid list never reaches a tree walk: it reads as the plain chain
        StickData invalid;
        invalid.stick_type = StickData::MULTILINE;
        invalid.polygon_points << QPointF(0, 0.3) << QPointF(0, 0.6);
        const QList<qint32> chain{-1, 0, 1, 2};
        invalid.vertex_parents = {-1, 2, 1, 0}; // cycle 1 <-> 2
        QCOMPARE(invalid.MultilineParents(), chain);
        invalid.vertex_parents = {-1, 0, 7, 1}; // out of range
        QCOMPARE(invalid.MultilineParents(), chain);
        invalid.vertex_parents = {-1, 0, 1};    // stale size
        QCOMPARE(invalid.MultilineParents(), chain);
    }

    // Per-vertex caps (StickData::vertex_caps), rendered on a 90° corner P1(100,200) ->
    // J(200,200) -> P2(200,100), half width 10, whose outer corner is the bottom-right one:
    // SHARP keeps the miter tip, BEVEL cuts it along the chord (200,210)-(210,200), ROUND
    // replaces it with the disc of radius 10 — and the inner side stays full for all three
    // (a forced bevel runs its inner edge through the vertex). A ROUND end gets a cap, the
    // others stop flat. Also: the historical defaults for a record without the list, and
    // the version-8 round trip
    void MultilineVertexCapsRender()
    {
        auto render = [](qint32 corner_cap, qint32 end_cap) {
            StickData m;
            m.stick_type = StickData::MULTILINE;
            m.my_line = QLineF(100, 200, 200, 100);
            m.vertex_widths << 20 << 20 << 20;
            m.vertex_curvatures << 0 << 0 << 0;
            m.vertex_caps << end_cap << corner_cap << end_cap;
            m.pen = QPen(Qt::black, 20, Qt::SolidLine, Qt::FlatCap);
            QGraphicsScene render_scene;
            render_scene.setSceneRect(0, 0, 400, 400);
            StickGraphicsItem *item = new StickGraphicsItem(&m); // la scena possiede la view
            render_scene.addItem(item);
            m.polygon_points << m.PolygonTransform().inverted().map(QPointF(200, 200));
            item->Refresh(0);
            QImage img(400, 400, QImage::Format_ARGB32_Premultiplied);
            img.fill(Qt::transparent);
            QPainter painter(&img);
            render_scene.render(&painter, QRectF(0, 0, 400, 400), QRectF(0, 0, 400, 400));
            painter.end();
            return img;
        };
        auto painted = [](const QImage &img, int x, int y) { return qAlpha(img.pixel(x, y)) > 0; };
        QImage sharp = render(StickData::CAP_SHARP, StickData::CAP_SHARP);
        QImage bevel = render(StickData::CAP_BEVEL, StickData::CAP_BEVEL);
        QImage round = render(StickData::CAP_ROUND, StickData::CAP_ROUND);
        QVERIFY2(painted(sharp, 208, 208), "SHARP lost its miter tip");
        QVERIFY2(!painted(bevel, 208, 208) && !painted(bevel, 206, 206), "BEVEL did not cut the corner");
        QVERIFY2(painted(bevel, 203, 203), "BEVEL cut inside its chord");
        QVERIFY2(!painted(round, 208, 208) && painted(round, 206, 206), "ROUND is not the disc");
        for (const QImage *img : {&sharp, &bevel, &round})
            QVERIFY2(painted(*img, 196, 196) && painted(*img, 150, 192) && painted(*img, 192, 150),
                     "the inner side of the corner is notched");
        QVERIFY2(painted(round, 94, 200) && painted(round, 200, 94), "a ROUND end has no cap");
        QVERIFY2(!painted(sharp, 94, 200) && !painted(bevel, 94, 200), "a flat end grew a cap");

        // historical defaults: sharp corners, round branch origins, ends after the pen cap
        StickData legacy;
        legacy.stick_type = StickData::MULTILINE;
        legacy.polygon_points << QPointF(0, 0.3) << QPointF(0.2, 0.5);
        legacy.vertex_parents = {-1, 0, 1, 1};               // J(1) forks: branch 2, P2 3
        legacy.pen.setCapStyle(Qt::FlatCap);
        const qint32 S = StickData::CAP_SHARP, R = StickData::CAP_ROUND;
        QCOMPARE(legacy.MultilineCaps(), (QList<qint32>{S, R, S, S}));
        legacy.pen.setCapStyle(Qt::RoundCap);
        QCOMPARE(legacy.MultilineCaps(), (QList<qint32>{R, R, R, R}));
        legacy.vertex_caps = {S, S};                          // stale size: ignored
        QCOMPARE(legacy.MultilineCaps(), (QList<qint32>{R, R, R, R}));

        // version 8 round trip; a version 7 record carries none
        StickData capped;
        capped.CopyFrom(legacy);
        capped.vertex_caps = {S, R, qint32(StickData::CAP_BEVEL), S};
        QByteArray bytes;
        { QDataStream out(&bytes, QIODevice::WriteOnly); out << capped; }
        StickData loaded;
        { QDataStream in(&bytes, QIODevice::ReadOnly); in >> loaded; }
        QCOMPARE(loaded.vertex_caps, capped.vertex_caps);
        QCOMPARE(loaded.vertex_parents, capped.vertex_parents);
        capped.version = 7;
        QByteArray old_bytes;
        { QDataStream out(&old_bytes, QIODevice::WriteOnly); out << capped; }
        StickData old_loaded;
        { QDataStream in(&old_bytes, QIODevice::ReadOnly); in >> old_loaded; }
        QVERIFY(old_loaded.vertex_caps.isEmpty());
        QCOMPARE(old_loaded.vertex_parents, capped.vertex_parents);
    }

    // A branch leaving a vertex where the main line TURNS, and turning back on it sharply:
    // joined to the incoming edge with a sharp miter (the first cut), that edge was carried
    // past the vertex — where the main line no longer goes — and stuck out as a spike. The
    // branch now starts flat at its vertex with a round disc as the join. Semi-transparent
    // on purpose: the disc lives in the bands' single path with their winding, so it neither
    // punches a hole (opposite winding cancels) nor darkens the fork (a second fill would)
    void MultilineBranchJoinHasNoSpike()
    {
        StickData m;
        m.stick_type = StickData::MULTILINE;
        m.my_line = QLineF(100, 200, 200, 100);              // P1 -> P2; the corner J (200,200) is interior
        m.vertex_widths << 16 << 16 << 16 << 16;
        m.vertex_curvatures << 0 << 0 << 0 << 0;
        m.pen = QPen(QColor(0, 0, 0, 128), 16, Qt::SolidLine, Qt::FlatCap);
        QGraphicsScene render_scene;
        render_scene.setSceneRect(0, 0, 400, 400);
        StickGraphicsItem *item = new StickGraphicsItem(&m); // la scena possiede la view
        render_scene.addItem(item);
        QTransform inv = m.PolygonTransform().inverted();
        m.polygon_points << inv.map(QPointF(200, 200)) << inv.map(QPointF(120, 260));
        m.vertex_parents = {-1, 0, 1, 1};                    // J <- P1, branch <- J, P2 <- J
        item->Refresh(0);
        QImage img(400, 400, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::transparent);
        QPainter painter(&img);
        render_scene.render(&painter, QRectF(0, 0, 400, 400), QRectF(0, 0, 400, 400));
        painter.end();
        auto alpha = [&img](int x, int y) { return qAlpha(img.pixel(x, y)); };
        const int once = alpha(150, 200); // the straight main line, painted once
        QVERIFY(qAbs(once - 128) <= 2);
        QVERIFY2(alpha(216, 195) == 0, "a spike sticks out of the fork");
        QVERIFY2(qAbs(alpha(160, 230) - once) <= 2, "the branch is not drawn");
        QVERIFY2(qAbs(alpha(205, 195) - once) <= 2, "the join disc cancels the band: a hole at the fork");
        QVERIFY2(qAbs(alpha(195, 204) - once) <= 2, "the fork is painted twice: darker than the line");
    }

    // Bug 3: the ROTATE tool pivots on the HANDLE (master origin + pivot_offset), not on
    // the master origin. With the handle offset to (300,100), a 180° drag orbits the
    // master's origin around the handle to the mirrored point.
    void RotateToolPivotsOnHandle()
    {
        AddFrame();
        StickData *master = DrawStick(QPointF(100,100), QPointF(100,200));
        StickFigure *fig = CurrentStickFigure();
        fig->pivot_offset = QPointF(200, 0);                     // handle at (300,100)
        QPointF handle = master->my_line.p1() + fig->pivot_offset;
        QPointF p1_before = master->my_line.p1();
        view->resize(800,600);
        view->SetTool(ROTATE);
        QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(QPointF(400,100)));
        QTest::mouseMove(view->viewport(),  view->mapFromScene(QPointF(400,100)));
        QTest::mouseMove(view->viewport(),  view->mapFromScene(QPointF(200,100))); // 180° around (300,100)
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(QPointF(200,100)));
        QPointF expected = 2*handle - p1_before;                 // mirror of p1 through the handle => (500,100)
        QVERIFY2(QLineF(master->my_line.p1(), expected).length() < 5.0,
                 "ROTATE tool did not pivot on the handle");
        view->SetTool(NOTOOL);
    }

    // Bug 2: pivot_offset persists and is anchored to the master, so translating the
    // figure (master drag) carries the handle. After a translate, the ROTATE tool still
    // pivots on master.p1 + offset (now at the moved location).
    void PivotHandleFollowsMasterTranslate()
    {
        AddFrame();
        StickData *master = DrawStick(QPointF(100,100), QPointF(100,200));
        StickFigure *fig = CurrentStickFigure();
        fig->pivot_offset = QPointF(200, 0);
        fig->Traslate(100, 50);                                  // move the whole figure
        QPointF handle = master->my_line.p1() + fig->pivot_offset; // follows the master
        QPointF p1_before = master->my_line.p1();
        view->resize(800,600);
        view->SetTool(ROTATE);
        QPointF a(handle.x() + 100, handle.y());                 // east of the (moved) handle
        QPointF b(handle.x() - 100, handle.y());                 // west => 180°
        QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(a));
        QTest::mouseMove(view->viewport(),  view->mapFromScene(a));
        QTest::mouseMove(view->viewport(),  view->mapFromScene(b));
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(b));
        QPointF expected = 2*handle - p1_before;
        QVERIFY2(QLineF(master->my_line.p1(), expected).length() < 5.0,
                 "handle did not follow the master translate (offset not maintained)");
        view->SetTool(NOTOOL);
    }

    // Multi-selection: a Ctrl-dragged pivot handle must survive a tool switch (e.g. to
    // ROTATE/SCALE) — switching used to recenter it to the selection default.
    void MultiSelectionPivotSurvivesToolSwitch()
    {
        AddFrame();
        StickFigure *f1 = CurrentStickFigure();
        DrawStick(QPointF(100,100), QPointF(100,200));   // stick on figure 1
        StickFigure *f2 = AddStick();
        DrawStick(QPointF(300,100), QPointF(300,200));   // stick on figure 2 (now current)
        view->resize(800,600);
        view->SetTool(NOTOOL);
        view->AddToMultiSelection(f1);
        view->AddToMultiSelection(f2);
        QVERIFY(view->MultiSelectionActive());

        QPointF custom(500, 450);
        view->multi_pivot = custom;      // simulate a Ctrl-drag of the group handle
        view->SetTool(ROTATE);           // switching tools must NOT recenter it
        QCOMPARE(view->multi_pivot, custom);
        view->SetTool(SCALE);
        QCOMPARE(view->multi_pivot, custom);
        view->SetTool(NOTOOL);
    }

    // deleting a chain member (any of them) must dissolve the WHOLE chain, not just
    // leave the survivors with a stale IK role pointing at a freed stick
    void DeletingChainMemberClearsWholeChain()
    {
        StickData *master, *child, *grandchild;
        BuildIkChainFixture(&master, &child, &grandchild);
        CommitIkChainFixture(master, grandchild);
        QCOMPARE(grandchild->ik_role, (qint32)StickData::IK_TARGET_ON);

        int child_idx = CurrentStickFigure()->stick_list.indexOf(child);
        // as the delete-key flow does (MyView::DeleteWholeStick()): the frame forgets the branch
        // first, or the next StoreUndo()'s UpdateFrameOrder() writes into the freed sticks
        CurrentFrame()->total_sticks.removeAll(child);
        CurrentFrame()->total_sticks.removeAll(grandchild);
        CurrentStickFigure()->DeleteStick(child_idx); // the middle node, and the grandchild with it

        // the grandchild is freed with its parent: only the survivor can be read
        QCOMPARE(master->ik_role, (qint32)StickData::IK_NONE);
        QVERIFY(master->ik_target == nullptr);
    }

    // FABRIK: dragging the target with the select tool reshapes the whole chain, and
    // clamps to the chain's combined reach instead of stretching past it
    void SolveIkChainReshapesAndClampsReach()
    {
        StickData *master, *child, *grandchild;
        BuildIkChainFixture(&master, &child, &grandchild);
        CommitIkChainFixture(master, grandchild);
        double total_length = master->my_line.length() + child->my_line.length() + grandchild->my_line.length();

        // bersaglio ben oltre il raggio raggiungibile: il target deve fermarsi esattamente
        // a total_length dall'ancora (master->my_line.p1(), che non si muove)
        SolveIkChain(master, QPointF(100, 100) + QPointF(0, total_length * 3));
        double reached = QLineF(master->my_line.p1(), grandchild->my_line.p2()).length();
        QVERIFY(qAbs(reached - total_length) < 2.5); // tolleranza dell'algoritmo (spec: 2 unità) + margine

        // l'ancora non si è mai mossa
        QCOMPARE(master->my_line.p1(), QPointF(100, 100));

        // un bersaglio raggiungibile viene raggiunto entro la tolleranza specificata
        QPointF reachable_target(100 + total_length * 0.5, 100);
        SolveIkChain(master, reachable_target);
        double final_dist = QLineF(grandchild->my_line.p2(), reachable_target).length();
        QVERIFY(final_dist <= 2.0);

        // la catena resta continua (nessun giunto si è staccato)
        QCOMPARE(master->my_line.p2(), child->my_line.p1());
        QCOMPARE(child->my_line.p2(), grandchild->my_line.p1());
    }

    // an independent chain end stays put while the master's origin is dragged (NOTOOL,
    // myview.cpp's CaptureIkPins()/RestoreIkPins() around RotateStickFigure()): the chain
    // re-solves to reach it, stretches toward it when out of reach, and turning the
    // independence off snaps the end back onto the chain
    void IndependentIkEndStaysWhenMasterMoves()
    {
        AddFrame();
        StickData *master = DrawStick(QPointF(100, 100), QPointF(100, 200));
        StickData *a = DrawStick(QPointF(100, 200), QPointF(100, 300));
        StickData *b = DrawStick(QPointF(100, 300), QPointF(100, 400));
        StickData *c = DrawStick(QPointF(100, 400), QPointF(100, 500));
        a->ik_role = StickData::IK_START;
        CommitIkChain(a, c);                 // a(start) -> b(node) -> c(target), under the master
        QCOMPARE(c->ik_role, (qint32)StickData::IK_TARGET_ON); // off by default
        SetIkTargetIndependent(c, true);
        QCOMPARE(c->ik_role, (qint32)StickData::IK_TARGET_INDEPENDENT);
        const QLineF c_before = c->my_line;

        view->resize(800, 600);
        view->SetTool(NOTOOL);
        // grab the master near its origin: the drag translates the whole figure, origin to mouse
        QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(QPointF(100, 105)));
        QTest::mouseMove(view->viewport(), view->mapFromScene(QPointF(100, 105)));
        QTest::mouseMove(view->viewport(), view->mapFromScene(QPointF(140, 145)));
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(QPointF(140, 145)));
        QVERIFY2(QLineF(master->my_line.p1(), QPointF(140, 145)).length() < 1.0, "the drag did not move the master");
        QVERIFY(QLineF(c->my_line.p2(), c_before.p2()).length() < 1e-6); // the end point did not follow
        QVERIFY(c->my_line != c_before);     // the end stick turned with the chain
        QVERIFY(QLineF(b->my_line.p2(), c->my_line.p1()).length() <= 2.0); // reachable: chain re-solved onto it

        // out of reach: the chain stretches toward the end point, which stays where it is, detached
        QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(QPointF(140, 150)));
        QTest::mouseMove(view->viewport(), view->mapFromScene(QPointF(140, 150)));
        QTest::mouseMove(view->viewport(), view->mapFromScene(QPointF(300, 150)));
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(QPointF(300, 150)));
        QVERIFY(QLineF(c->my_line.p2(), c_before.p2()).length() < 1e-6);
        QVERIFY(QLineF(b->my_line.p2(), c->my_line.p1()).length() > 10.0);

        SetIkTargetIndependent(c, false);
        QCOMPARE(c->ik_role, (qint32)StickData::IK_TARGET_ON);
        QVERIFY(QLineF(b->my_line.p2(), c->my_line.p1()).length() < 1e-6); // snapped onto the chain
        QVERIFY(qAbs(c->my_line.length() - c_before.length()) < 1e-6);     // moved, not reshaped
        view->SetTool(NOTOOL);
    }

    // "Stop when out of reach": a master drag that would take an independent end out of its
    // chain's reach stops instead of detaching it (myview.cpp's RestoreIkPins() -> RestoreIkPose()
    // around RotateStickFigure()); the detaching mode lets the same drag through, and turning the
    // stop on re-attaches a detached end
    void StopModeIndependentEndBlocksMasterMove()
    {
        AddFrame();
        StickData *master = DrawStick(QPointF(100, 100), QPointF(100, 200));
        StickData *a = DrawStick(QPointF(100, 200), QPointF(100, 300));
        StickData *b = DrawStick(QPointF(100, 300), QPointF(100, 400));
        StickData *c = DrawStick(QPointF(100, 400), QPointF(100, 500));
        a->ik_role = StickData::IK_START;
        CommitIkChain(a, c);                 // the chain reaches 300 from a's origin
        SetIkTargetIndependent(c, true);
        SetIkTargetStopsMoves(c, true);
        QCOMPARE(c->ik_role, (qint32)StickData::IK_TARGET_INDEPENDENT_STOP);
        QVERIFY(StickIsInActiveIkChain(a));
        const QPointF end = c->my_line.p2(); // the fixed end point
        auto end_kept = [c, end]() { return QLineF(c->my_line.p2(), end).length() < 1e-6; };
        auto drag = [this](QPointF from, QPointF to) {
            QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(from));
            QTest::mouseMove(view->viewport(), view->mapFromScene(from));
            QTest::mouseMove(view->viewport(), view->mapFromScene(to));
            QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(to));
        };

        view->resize(800, 600);
        view->SetTool(NOTOOL);
        drag(QPointF(100, 105), QPointF(120, 145)); // within reach: moves, the end stays put
        QVERIFY2(QLineF(master->my_line.p1(), QPointF(120, 145)).length() < 1.0, "the drag did not move the master");
        QVERIFY(end_kept());
        QVERIFY(QLineF(b->my_line.p2(), c->my_line.p1()).length() <= 2.0);

        drag(QPointF(120, 150), QPointF(300, 150)); // out of reach: the master stops short
        QVERIFY(master->my_line.p1().x() < 130);
        QVERIFY(end_kept());
        QVERIFY(QLineF(b->my_line.p2(), c->my_line.p1()).length() <= 2.0); // still attached

        SetIkTargetStopsMoves(c, false);     // detaching mode: the same drag goes through
        QCOMPARE(c->ik_role, (qint32)StickData::IK_TARGET_INDEPENDENT);
        drag(QPointF(120, 150), QPointF(300, 150));
        QVERIFY(QLineF(master->my_line.p1(), QPointF(300, 150)).length() < 1.0);
        QVERIFY(end_kept());
        QVERIFY(QLineF(b->my_line.p2(), c->my_line.p1()).length() > 10.0);

        // a stopping end that is detached never freezes the figure: moving back toward it works
        c->ik_role = StickData::IK_TARGET_INDEPENDENT_STOP;
        drag(QPointF(300, 155), QPointF(250, 155));
        QVERIFY(QLineF(master->my_line.p1(), QPointF(250, 155)).length() < 1.0);

        SetIkTargetStopsMoves(c, false);
        c->my_line.translate(0, 200);        // far out of reach
        SetIkTargetStopsMoves(c, true);      // turning the stop on re-attaches the end (snapped)
        QVERIFY(QLineF(b->my_line.p2(), c->my_line.p1()).length() <= 2.5);
        view->SetTool(NOTOOL);
    }

    // rotating, or Plastic-Moving with Ctrl (the whole subtree shifts), any ancestor of an
    // independent end acts like a master move on its chain: the end point stays put and the
    // chain re-solves (myview.cpp's CaptureIkPins()/RestoreIkPins() around RotateStickFigure()
    // and Manipulate())
    void MovingIkChainAncestorKeepsIndependentEnd()
    {
        struct Restore { MyView *v; ~Restore() { v->SetTool(NOTOOL); } } restore{view};
        AddFrame();
        DrawStick(QPointF(100, 100), QPointF(100, 200));                // master
        StickData *y = DrawStick(QPointF(100, 200), QPointF(100, 300)); // two sticks above the chain
        StickData *x = DrawStick(QPointF(100, 300), QPointF(100, 400));
        StickData *c = DrawStick(QPointF(100, 400), QPointF(160, 480)); // bent, so it has slack
        StickData *d = DrawStick(QPointF(160, 480), QPointF(100, 560));
        StickData *e = DrawStick(QPointF(100, 560), QPointF(100, 660));
        c->ik_role = StickData::IK_START;
        CommitIkChain(c, e);
        SetIkTargetIndependent(e, true);
        const QPointF end = e->my_line.p2();
        auto end_kept = [&]() {
            return QLineF(e->my_line.p2(), end).length() < 1e-6                 // the end point did not move
                    && QLineF(c->my_line.p1(), x->my_line.p2()).length() < 1e-3  // the chain's start did
                    && QLineF(d->my_line.p2(), e->my_line.p1()).length() <= 2.0; // reachable: re-solved onto it
        };
        view->resize(800, 600);

        view->SetTool(NOTOOL);               // rotate the grandparent of the chain's start
        QLineF y_before = y->my_line;
        QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(QPointF(100, 280)));
        QTest::mouseMove(view->viewport(), view->mapFromScene(QPointF(100, 280)));
        QTest::mouseMove(view->viewport(), view->mapFromScene(QPointF(120, 275)));
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(QPointF(120, 275)));
        QVERIFY2(QLineF(y->my_line.p2(), y_before.p2()).length() > 10.0, "the drag did not rotate the ancestor");
        QVERIFY(end_kept());

        view->SetTool(MANIPULATE);           // Ctrl Plastic Move: the subtree follows rigidly
        y_before = y->my_line;
        const QPoint press = view->mapFromScene(y->my_line.pointAt(0.5));
        const QPoint to = view->mapFromScene(QPointF(115, 290));
        QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::ControlModifier, press);
        QMouseEvent move(QEvent::MouseMove, QPointF(to), QPointF(view->viewport()->mapToGlobal(to)),
                         Qt::NoButton, Qt::LeftButton, Qt::ControlModifier);
        QApplication::sendEvent(view->viewport(), &move);
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::ControlModifier, to);
        QVERIFY2(QLineF(y->my_line.p2(), y_before.p2()).length() > 5.0, "the Plastic Move did not move the ancestor");
        QVERIFY(end_kept());
    }

    // the independence is a target role, so split (Chop) and merge (Weld) hand it to the
    // new chain end; turning the chain off ends it and snaps the end back
    void IndependentIkEndPassesThroughChopWeldAndToggle()
    {
        StickData *master, *child, *grandchild;
        BuildIkChainFixture(&master, &child, &grandchild);
        StickFigure *figure = CurrentStickFigure();
        CommitIkChainFixture(master, grandchild);
        SetIkTargetIndependent(grandchild, true);
        QVERIFY(StickIsInActiveIkChain(child));

        StickData *added = figure->Chop(grandchild); // the free-end half becomes the end
        QCOMPARE(added->ik_role, (qint32)StickData::IK_TARGET_INDEPENDENT);
        QCOMPARE(grandchild->ik_role, (qint32)StickData::IK_NODE);
        QCOMPARE(master->ik_target, added);

        for (StickData *s : figure->Weld(grandchild)) // merge it back; freed sticks leave the frame
            CurrentFrame()->total_sticks.removeAll(s);
        QCOMPARE(grandchild->ik_role, (qint32)StickData::IK_TARGET_INDEPENDENT);
        QCOMPARE(master->ik_target, grandchild);

        grandchild->my_line.translate(30, 0); // detached, as after an out-of-reach master move
        ToggleIkChain(grandchild);
        QCOMPARE(grandchild->ik_role, (qint32)StickData::IK_TARGET_OFF);
        QVERIFY(QLineF(grandchild->my_line.p1(), child->my_line.p2()).length() < 1e-6);
    }

    // consecutive chains: dragging the first chain's end acts on the next chain like a master
    // move: its independent end stays put and that chain re-solves to reach it. Replicates the
    // NOTOOL IK-target drag in MyView::mouseMoveEvent() (CaptureIkPins/SolveIkChain/RestoreIkPins)
    void ConsecutiveIkChainKeepsIndependentEndWhenInnerEndMoves()
    {
        AddFrame();
        DrawStick(QPointF(100, 100), QPointF(100, 200));                // master
        StickData *a = DrawStick(QPointF(100, 200), QPointF(100, 300));
        StickData *b = DrawStick(QPointF(100, 300), QPointF(100, 400));
        StickData *c = DrawStick(QPointF(100, 400), QPointF(160, 480)); // bent, so it has slack
        StickData *d = DrawStick(QPointF(160, 480), QPointF(100, 560));
        StickData *e = DrawStick(QPointF(100, 560), QPointF(100, 660));
        a->ik_role = StickData::IK_START;
        CommitIkChain(a, b);                 // inner chain: a -> b
        c->ik_role = StickData::IK_START;
        CommitIkChain(c, e);                 // outer chain: c -> d -> e, past b
        SetIkTargetIndependent(e, true);
        const QLineF e_before = e->my_line;

        const QList<IkPin> pins = CaptureIkPins(b);
        SolveIkChain(a, QPointF(110, 380));  // drag the inner chain's end
        RestoreIkPins(pins);

        QVERIFY(QLineF(b->my_line.p2(), QPointF(110, 380)).length() <= 2.0); // the inner end moved
        QVERIFY(QLineF(c->my_line.p1(), b->my_line.p2()).length() < 1e-3);   // the outer chain's start with it
        QVERIFY(QLineF(e->my_line.p2(), e_before.p2()).length() < 1e-6);     // the independent end point did not
        QVERIFY(QLineF(d->my_line.p2(), e->my_line.p1()).length() <= 2.0);    // reachable: re-solved onto it
    }

    // "Reverse bend": a straight chain bends to its start role's side instead of staying
    // stuck straight, toggling turns it over in place, and later solves keep the new side
    void ReverseBendTurnsChainOverAndSolverKeepsSide()
    {
        StickData *master, *child, *grandchild;
        BuildIkChainFixture(&master, &child, &grandchild); // straight, 3 links of 100
        CommitIkChainFixture(master, grandchild);
        QCOMPARE(master->ik_role, (qint32)StickData::IK_START); // straight: the positive side

        SolveIkChain(master, QPointF(100, 300)); // on the chain's own line, within reach
        QVERIFY(IkBendSide(IkChainJoints(master)) > 1.0);
        QVERIFY(QLineF(grandchild->my_line.p2(), QPointF(100, 300)).length() <= 2.0);

        const QPointF end = grandchild->my_line.p2();
        SetIkBendReversed(master, true);
        QCOMPARE(master->ik_role, (qint32)StickData::IK_START_REVERSED);
        QVERIFY(IkBendSide(IkChainJoints(master)) < -1.0);                 // turned over
        QVERIFY(QLineF(grandchild->my_line.p2(), end).length() <= 2.0);  // the end stayed

        SolveIkChain(master, QPointF(180, 250)); // an ordinary drag keeps the side
        QVERIFY(IkBendSide(IkChainJoints(master)) < 0);
        QCOMPARE(master->my_line.p2(), child->my_line.p1());   // still continuous
        QCOMPARE(child->my_line.p2(), grandchild->my_line.p1());
    }

    // a chain takes the side it was drawn with; a figure saved before the side was stored
    // (record version < 4) takes it from its pose at load, a current one keeps its role
    void IkBendSideFollowsDrawingAndOldFiles()
    {
        AddFrame();
        StickData *start = DrawStick(QPointF(100, 100), QPointF(100, 200));
        DrawStick(QPointF(100, 200), QPointF(160, 280));      // bent to screen right, going down
        StickData *end = DrawStick(QPointF(160, 280), QPointF(100, 360));
        start->ik_role = StickData::IK_START;
        CommitIkChain(start, end);
        QCOMPARE(start->ik_role, (qint32)StickData::IK_START_REVERSED); // drawn bent negative

        start->ik_role = StickData::IK_START; // what a file from before the stored side holds
        StickFigureData *data = ExtractStickFigureData(*CurrentStickFigure());
        auto read_back = [&data](qint32 version) {
            data->version = version;
            QByteArray bytes;
            {
                QDataStream out(&bytes, QIODevice::WriteOnly);
                out << *data;
            }
            StickFigureData read;
            QDataStream in(bytes);
            in >> read;
            return read.stick_list.value(0) ? read.stick_list[0]->ik_role : qint32(-1);
        };
        QCOMPARE(read_back(3), (qint32)StickData::IK_START_REVERSED);              // migrated from the pose
        QCOMPARE(read_back(StickFigureData::CURRENT_VERSION), (qint32)StickData::IK_START); // stored side kept
        delete data;
    }

    // an ACTIVE chain blocks the normal per-stick rotate drag for its START/NODE
    // members (only the target responds, and via FABRIK, not a rotation)
    void ActiveChainBlocksNormalRotateOnNonTargetMembers()
    {
        StickData *master, *child, *grandchild;
        BuildIkChainFixture(&master, &child, &grandchild);
        CommitIkChainFixture(master, grandchild);
        QLineF child_line_before = child->my_line;

        view->resize(800, 600);
        view->SetTool(NOTOOL);
        // click sul nodo di mezzo e trascina: dovrebbe essere bloccato (nessun movimento)
        QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                          view->mapFromScene(QPointF(100, 300)));
        QTest::mouseMove(view->viewport(), view->mapFromScene(QPointF(250, 300)));
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                            view->mapFromScene(QPointF(250, 300)));

        QCOMPARE(child->my_line, child_line_before);
        view->SetTool(NOTOOL);
    }

    // native (.stck-style, in-memory) round trip carries the chain: roles plus the
    // start/target pointers, remapped onto the copies exactly like parent/children
    void IkChainSurvivesExtractAndPopulate()
    {
        StickData *master, *child, *grandchild;
        BuildIkChainFixture(&master, &child, &grandchild);
        CommitIkChainFixture(master, grandchild);

        StickFigureData *extracted = ExtractStickFigureData(*CurrentStickFigure());
        QCOMPARE(extracted->stick_list[0]->ik_role, (qint32)StickData::IK_START);
        QCOMPARE(extracted->stick_list[1]->ik_role, (qint32)StickData::IK_NODE);
        QCOMPARE(extracted->stick_list[2]->ik_role, (qint32)StickData::IK_TARGET_ON);
        QCOMPARE(extracted->stick_list[0]->ik_target, extracted->stick_list[2]);
        QCOMPARE(extracted->stick_list[2]->ik_start, extracted->stick_list[0]);

        StickFigure fresh_figure;
        fresh_figure.scene = scene;
        PopulateLiveStickFigure(&fresh_figure, *extracted, false, false);
        QCOMPARE(fresh_figure.stick_list[0]->ik_role, (qint32)StickData::IK_START);
        QCOMPARE(fresh_figure.stick_list[0]->ik_target, fresh_figure.stick_list[2]);
        QCOMPARE(fresh_figure.stick_list[2]->ik_start, fresh_figure.stick_list[0]);
        delete extracted;
    }

    // undo: chain creation (the second click's commit) is one undoable step
    void DrawIkChainCreationIsUndoable()
    {
        StickData *master, *child, *grandchild;
        BuildIkChainFixture(&master, &child, &grandchild);
        view->resize(800, 600);
        view->SetTool(DRAW_IK);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                          view->mapFromScene(QPointF(100, 100)));
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                          view->mapFromScene(QPointF(100, 350)));
        QCOMPARE(grandchild->ik_role, (qint32)StickData::IK_TARGET_ON);

        view->undo_stack->undo();
        // il frame è stato ricostruito dallo snapshot: ripesca gli stick per indice
        StickFigure *restored_figure = CurrentStickFigure();
        QCOMPARE(restored_figure->stick_list[2]->ik_role, (qint32)StickData::IK_NONE);

        view->undo_stack->redo();
        QCOMPARE(CurrentStickFigure()->stick_list[2]->ik_role, (qint32)StickData::IK_TARGET_ON);

        view->SetTool(NOTOOL);
    }

    // A single Undo of a 2-click chain creation must clear ALL roles (start included), so
    // both the start and the target can anchor a NEW chain. The gesture used to push two
    // undo steps, so one Undo reversed only the commit and left the start stuck on
    // IK_START (and the target on an orphan role) — neither reusable (Group D follow-up).
    void UndoingChainCreationClearsAllRolesForReuse()
    {
        StickData *master, *child, *grandchild;
        BuildIkChainFixture(&master, &child, &grandchild);
        view->resize(800, 600);
        view->SetTool(DRAW_IK);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                          view->mapFromScene(QPointF(100, 100)));
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                          view->mapFromScene(QPointF(100, 350)));
        QCOMPARE(master->ik_role, (qint32)StickData::IK_START);
        QCOMPARE(grandchild->ik_role, (qint32)StickData::IK_TARGET_ON);

        view->undo_stack->undo(); // ONE undo must remove the whole gesture

        StickFigure *fig = CurrentStickFigure(); // frame rebuilt: old pointers are stale
        QCOMPARE(fig->stick_list[0]->ik_role, (qint32)StickData::IK_NONE); // start reusable
        QCOMPARE(fig->stick_list[2]->ik_role, (qint32)StickData::IK_NONE); // target reusable

        // and the same sticks can indeed anchor a fresh chain again
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                          view->mapFromScene(QPointF(100, 100)));
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                          view->mapFromScene(QPointF(100, 350)));
        QCOMPARE(fig->stick_list[0]->ik_role, (qint32)StickData::IK_START);
        QCOMPARE(fig->stick_list[2]->ik_role, (qint32)StickData::IK_TARGET_ON);

        view->SetTool(NOTOOL);
    }

    // ---- IK graph semantics under stick split (Chop) / merge (Weld) / figure merge+split ----

    // splitting an IK_NODE leaves both halves as IK_NODE and the chain intact (spec)
    void ChopIkNodeKeepsBothNodes()
    {
        StickData *master, *child, *grandchild;
        BuildIkChainFixture(&master, &child, &grandchild);
        StickFigure *figure = CurrentStickFigure();
        master->ik_role = StickData::IK_START;
        CommitIkChain(master, grandchild); // master(start)->child(node)->grandchild(target)
        QCOMPARE(child->ik_role, (qint32)StickData::IK_NODE);

        StickData *added = figure->Chop(child); // splitta il nodo
        QCOMPARE(child->ik_role, (qint32)StickData::IK_NODE);
        QCOMPARE(added->ik_role, (qint32)StickData::IK_NODE);
        QCOMPARE(master->ik_target, grandchild);
        QCOMPARE(grandchild->ik_start, master);
        QVERIFY(StickIsInActiveIkChain(added));
    }

    // splitting the target: the free-end child inherits the target role, the parent
    // becomes a node, and the start's target pointer follows the new effector (spec)
    void ChopIkTargetMovesRoleToChild()
    {
        StickData *master, *child, *grandchild;
        BuildIkChainFixture(&master, &child, &grandchild);
        StickFigure *figure = CurrentStickFigure();
        master->ik_role = StickData::IK_START;
        CommitIkChain(master, grandchild);

        StickData *added = figure->Chop(grandchild); // splitta il target
        QCOMPARE(added->ik_role, (qint32)StickData::IK_TARGET_ON);
        QCOMPARE(grandchild->ik_role, (qint32)StickData::IK_NODE);
        QCOMPARE(master->ik_target, added);
        QCOMPARE(added->ik_start, master);
        QVERIFY(StickIsInActiveIkChain(grandchild));
    }

    // splitting the start (beginning): parent keeps the start/anchor, child becomes a node
    void ChopIkStartKeepsRoleOnParent()
    {
        StickData *master, *child, *grandchild;
        BuildIkChainFixture(&master, &child, &grandchild);
        StickFigure *figure = CurrentStickFigure();
        master->ik_role = StickData::IK_START;
        CommitIkChain(master, grandchild);

        StickData *added = figure->Chop(master); // splitta l'inizio
        QCOMPARE(master->ik_role, (qint32)StickData::IK_START);
        QCOMPARE(added->ik_role, (qint32)StickData::IK_NODE);
        QCOMPARE(master->ik_target, grandchild);
        QVERIFY(StickIsInActiveIkChain(added));
    }

    // welding the target into its parent node makes the surviving stick the target (spec)
    void WeldTargetIntoNodeBecomesTarget()
    {
        StickData *master, *child, *grandchild;
        BuildIkChainFixture(&master, &child, &grandchild);
        StickFigure *figure = CurrentStickFigure();
        master->ik_role = StickData::IK_START;
        CommitIkChain(master, grandchild);

        QList<StickData*> welded = figure->Weld(child); // assorbe il target grandchild
        QVERIFY(welded.contains(grandchild));
        for (StickData *s : welded) // freed by Weld(): the frame must forget them (as ChopAndWeld does)
            CurrentFrame()->total_sticks.removeAll(s);
        QCOMPARE(child->ik_role, (qint32)StickData::IK_TARGET_ON);
        QCOMPARE(master->ik_target, child);
        QCOMPARE(child->ik_start, master);
    }

    // welding a 2-stick chain's start onto its own target leaves no room for a chain:
    // the "check ancestry, delete if insufficient" pass dissolves it (spec)
    void WeldStartAndTargetDissolvesChain()
    {
        AddFrame();
        StickFigure *figure = CurrentStickFigure();
        StickData *start = DrawStick(QPointF(100, 100), QPointF(100, 200));
        StickData *target = DrawStick(QPointF(100, 200), QPointF(100, 300));
        start->ik_role = StickData::IK_START;
        CommitIkChain(start, target); // catena a 2 stick: start->target

        for (StickData *s : figure->Weld(start)) // assorbe il target dentro lo start; freed sticks leave the frame
            CurrentFrame()->total_sticks.removeAll(s);
        QCOMPARE(figure->stick_list.count(), 1);
        QCOMPARE(start->ik_role, (qint32)StickData::IK_NONE);
        QCOMPARE(start->ik_target, static_cast<StickData*>(nullptr));
    }

    // merging a figure that carries a chain grafts the chain (roles + pointers) into the host
    void MergeStickFiguresInheritsChain()
    {
        AddFrame();
        StickFigure *main_figure = CurrentStickFigure();
        StickData *main_stick = DrawStick(QPointF(100, 100), QPointF(100, 200));
        StickFigure *to_join = AddStick("joined");
        StickData *j_start = DrawStick(QPointF(300, 100), QPointF(300, 200));
        StickData *j_mid   = DrawStick(QPointF(300, 200), QPointF(300, 300));
        StickData *j_target= DrawStick(QPointF(300, 300), QPointF(300, 400));
        j_start->ik_role = StickData::IK_START;
        CommitIkChain(j_start, j_target);

        view->RemoveHandles(main_figure);
        MergeStickFigures(main_figure, main_stick, to_join);
        view->AddHandles(main_figure);

        // ritrova i cloni per geometria (l'ordine è: originale, linker, poi i cloni di to_join)
        StickData *start_clone = nullptr, *target_clone = nullptr;
        for(StickData *s : main_figure->stick_list){
            if(s->ik_role == StickData::IK_START) start_clone = s;
            if(s->ik_role == StickData::IK_TARGET_ON) target_clone = s;
        }
        QVERIFY(start_clone != nullptr);
        QVERIFY(target_clone != nullptr);
        QCOMPARE(start_clone->ik_target, target_clone);
        QCOMPARE(target_clone->ik_start, start_clone);
        QVERIFY(StickIsInActiveIkChain(target_clone));
    }

    // splitting a figure along a chain: a chain wholly inside the moved subtree is
    // inherited by the branch; a chain crossing the split point is broken on both sides (spec)
    void SplitStickFigureBreaksSpanningChainKeepsContained()
    {
        // contained: catena interamente sotto il punto di split
        {
            AddFrame();
            StickFigure *figure = CurrentStickFigure();
            /*master*/ DrawStick(QPointF(100, 100), QPointF(100, 200));
            StickData *b = DrawStick(QPointF(100, 200), QPointF(100, 300)); // punto di split (start della catena)
            StickData *c = DrawStick(QPointF(100, 300), QPointF(100, 400));
            StickData *d = DrawStick(QPointF(100, 400), QPointF(100, 500));
            b->ik_role = StickData::IK_START;
            CommitIkChain(b, d); // catena b->c->d, tutta nel sottoalbero di b
            Q_UNUSED(c);
            figure->current_stick = b;
            view->SplitStickFigure();
            StickFigure *branch = CurrentStickFigure();
            QVERIFY(branch != figure);
            StickData *bs = nullptr, *bt = nullptr;
            for(StickData *s : branch->stick_list){
                if(s->ik_role == StickData::IK_START) bs = s;
                if(s->ik_role == StickData::IK_TARGET_ON) bt = s;
            }
            QVERIFY(bs != nullptr); // la catena è stata ereditata dal branch
            QVERIFY(bt != nullptr);
            QCOMPARE(bs->ik_target, bt);
        }
        // spanning: start sopra il punto di split, target sotto → catena spezzata ovunque
        {
            AddFrame();
            StickFigure *figure = CurrentStickFigure();
            /*master*/ DrawStick(QPointF(500, 100), QPointF(500, 200));
            StickData *b = DrawStick(QPointF(500, 200), QPointF(500, 300)); // start
            StickData *c = DrawStick(QPointF(500, 300), QPointF(500, 400)); // punto di split (nodo)
            StickData *d = DrawStick(QPointF(500, 400), QPointF(500, 500)); // target
            b->ik_role = StickData::IK_START;
            CommitIkChain(b, d);
            figure->current_stick = c;
            view->SplitStickFigure();
            StickFigure *branch = CurrentStickFigure();
            // lato split: catena sciolta da DeleteStick(c)
            QCOMPARE(b->ik_role, (qint32)StickData::IK_NONE);
            // lato branch: nessun ruolo IK sopravvive (mancava lo start)
            for(StickData *s : branch->stick_list)
                QCOMPARE(s->ik_role, (qint32)StickData::IK_NONE);
        }
    }

    // ================= STK / .nodes conversion (STK_IMPORT_EXPORT_PLAN.md §7) =================

private:
    QTemporaryDir stk_temp_dir;

    static QString SamplePath(const QString &relative)
    {
        return QStringLiteral(TESTS_SOURCE_DIR "/data/") + relative;
    }

    QString WriteTempFile(const QByteArray &bytes)
    {
        static int counter = 0;
        QString path = stk_temp_dir.filePath(QStringLiteral("stk_case_%1.bin").arg(counter++));
        QFile file(path);
        file.open(QIODevice::WriteOnly);
        file.write(bytes);
        file.close();
        return path;
    }

    static QByteArray ReadFileBytes(const QString &path)
    {
        QFile file(path);
        file.open(QIODevice::ReadOnly);
        return file.readAll();
    }

    // raw zlib inflate via qUncompress (needs the 4-byte big-endian size-hint prefix)
    static QByteArray InflateZlib(const QByteArray &zlib_stream)
    {
        quint32 hint = quint32(zlib_stream.size()) * 30 + 1024;
        QByteArray framed;
        framed.append(char((hint >> 24) & 0xFF));
        framed.append(char((hint >> 16) & 0xFF));
        framed.append(char((hint >> 8) & 0xFF));
        framed.append(char(hint & 0xFF));
        framed.append(zlib_stream);
        return qUncompress(framed);
    }

    static void PutU16(QByteArray &out, quint16 v)
    {
        out.append(char(v & 0xFF));
        out.append(char((v >> 8) & 0xFF));
    }
    static void PutI32(QByteArray &out, qint32 v)
    {
        for (int i = 0; i < 4; i++)
            out.append(char((quint32(v) >> (8 * i)) & 0xFF));
    }
    static void PutF32(QByteArray &out, float v)
    {
        quint32 u;
        memcpy(&u, &v, 4);
        PutI32(out, qint32(u));
    }
    static void PutF64(QByteArray &out, double v)
    {
        quint64 u;
        memcpy(&u, &v, 8);
        for (int i = 0; i < 8; i++)
            out.append(char((u >> (8 * i)) & 0xFF));
    }

    // a modern-format .stk file from a hand-built payload ('z' + raw zlib stream)
    QString WriteModernStkFile(const QByteArray &payload)
    {
        QByteArray bytes;
        bytes.append(char(0x7A));
        bytes.append(qCompress(payload, 9).mid(4));
        return WriteTempFile(bytes);
    }

    // one default modern segment record (len 48, straight up, width 6) for flags 0xBF
    static QByteArray DefaultSegmentRecord()
    {
        QByteArray seg;
        PutF32(seg, 48.0f);
        PutF64(seg, -M_PI / 2);
        PutF32(seg, 6.0f);
        return seg;
    }

private slots:
    void StkImportBasicStickman()
    {
        QStringList warnings;
        QString error;
        StickFigureData *figure = StkFormat::ImportStk(
                    SamplePath("stk/basic stickman with a torso two arms two legs and a round head.stk"),
                    QPointF(400, 300), &warnings, &error);
        QVERIFY2(figure, qPrintable(error));
        QCOMPARE(figure->stick_list.count(), 6);
        QCOMPARE(figure->master_stick, figure->stick_list[0]);
        QCOMPARE(figure->current_stick, figure->master_stick);
        // torso->arm chain: attached at the master's free end, NOT a stepchild
        QCOMPARE(figure->stick_list[1]->parent, figure->master_stick);
        QVERIFY(!figure->stick_list[1]->stepchild);
        QCOMPARE(figure->stick_list[1]->my_line.p1(), figure->master_stick->my_line.p2());
        // legs: attached at the origin -> stepchildren sharing the master's P1
        QVERIFY(figure->stick_list[2]->stepchild);
        QCOMPARE(figure->stick_list[2]->parent, figure->master_stick);
        QCOMPARE(figure->stick_list[2]->my_line.p1(), figure->master_stick->my_line.p1());
        QVERIFY(figure->stick_list[3]->stepchild);
        // round head
        QCOMPARE(figure->stick_list[5]->stick_type, qint32(StickData::CIRCLE));
        // flattened all-descendants children list on the master
        QCOMPARE(figure->master_stick->children.count(), 5);
        QVERIFY(warnings.isEmpty());
        delete figure;
    }

    void StkImportSingleFeatureFiles()
    {
        QString error;
        QStringList warnings;

        StickFigureData *plain = StkFormat::ImportStk(SamplePath("stk/single stick.stk"),
                                                      QPointF(0, 0), &warnings, &error);
        QVERIFY2(plain, qPrintable(error));
        QCOMPARE(plain->stick_list.count(), 1);
        QCOMPARE(plain->stick_list[0]->stick_type, qint32(StickData::LINE));
        QCOMPARE(plain->stick_list[0]->pen.widthF(), 6.0);
        QCOMPARE(plain->stick_list[0]->pen.capStyle(), Qt::RoundCap);
        QCOMPARE(plain->stick_list[0]->pen.color(), QColor(0, 0, 0));
        QCOMPARE(plain->stick_list[0]->my_line.length(), 48.0);
        delete plain;

        StickFigureData *thick = StkFormat::ImportStk(SamplePath("stk/single stick with increased line fill.stk"),
                                                      QPointF(0, 0), &warnings, &error);
        QVERIFY2(thick, qPrintable(error));
        QCOMPARE(thick->stick_list[0]->pen.widthF(), 11.0);
        delete thick;

        StickFigureData *squared = StkFormat::ImportStk(SamplePath("stk/single squared stick.stk"),
                                                        QPointF(0, 0), &warnings, &error);
        QVERIFY2(squared, qPrintable(error));
        QCOMPARE(squared->stick_list[0]->stick_type, qint32(StickData::LINE));
        QCOMPARE(squared->stick_list[0]->pen.capStyle(), Qt::SquareCap);
        delete squared;

        StickFigureData *red = StkFormat::ImportStk(SamplePath("stk/single squared stick red color.stk"),
                                                    QPointF(0, 0), &warnings, &error);
        QVERIFY2(red, qPrintable(error));
        QCOMPARE(red->stick_list[0]->pen.color(), QColor(255, 0, 0));
        delete red;

        StickFigureData *circle = StkFormat::ImportStk(SamplePath("stk/single circle.stk"),
                                                       QPointF(0, 0), &warnings, &error);
        QVERIFY2(circle, qPrintable(error));
        QCOMPARE(circle->stick_list[0]->stick_type, qint32(StickData::CIRCLE));
        QCOMPARE(circle->stick_list[0]->brush.color(), QColor(Qt::white));
        QCOMPARE(circle->stick_list[0]->img_w_scale, 1.0f);
        delete circle;

        StickFigureData *filled = StkFormat::ImportStk(SamplePath("stk/single circle with line and fill color changed.stk"),
                                                       QPointF(0, 0), &warnings, &error);
        QVERIFY2(filled, qPrintable(error));
        QCOMPARE(filled->stick_list[0]->stick_type, qint32(StickData::CIRCLE));
        QCOMPARE(filled->stick_list[0]->brush.color(), QColor(0xBB, 0x47, 0x47));
        delete filled;

        StickFigureData *chain = StkFormat::ImportStk(SamplePath("stk/two contactened sticks.stk"),
                                                      QPointF(0, 0), &warnings, &error);
        QVERIFY2(chain, qPrintable(error));
        QCOMPARE(chain->stick_list.count(), 2);
        QCOMPARE(chain->stick_list[1]->parent, chain->stick_list[0]);
        QVERIFY(!chain->stick_list[1]->stepchild);
        QCOMPARE(chain->stick_list[1]->my_line.p1(), chain->stick_list[0]->my_line.p2());
        delete chain;
    }

    // the polyfill of this sample (3 verts, red) now imports as a POLYGON stick
    // attached to the joint of its first vertex, instead of being skipped
    void StkImportPolyfillTriangleWarns()
    {
        QStringList warnings;
        QString error;
        StickFigureData *figure = StkFormat::ImportStk(
                    SamplePath("stk/two sticks and a polygon fill forming a red triangle.stk"),
                    QPointF(0, 0), &warnings, &error);
        QVERIFY2(figure, qPrintable(error));
        QCOMPARE(figure->stick_list.count(), 3); // 2 segments + the imported polygon
        StickData *poly = figure->stick_list.last();
        QCOMPARE(poly->stick_type, qint32(StickData::POLYGON));
        QCOMPARE(poly->polygon_points.count(), 3);
        QCOMPARE(poly->brush.color().red(), 255);
        QVERIFY(poly->parent != nullptr); // welded to the joint of its first vertex
        // the triangle's vertices are the segments' joints: each mapped vertex must sit
        // on an endpoint of one of the two imported segments
        QTransform t = poly->PolygonTransform();
        for (const QPointF &pt : poly->polygon_points) {
            QPointF v = t.map(pt);
            bool on_a_joint = false;
            for (StickData *s : figure->stick_list) {
                if (s == poly)
                    continue;
                on_a_joint |= QLineF(v, s->my_line.p1()).length() < 0.1
                        || QLineF(v, s->my_line.p2()).length() < 0.1;
            }
            QVERIFY(on_a_joint);
        }
        QVERIFY(warnings.join(" ").contains("polygon"));
        delete figure;
    }

    // builds a LINE master + POLYGON child, exports, re-imports, and checks the polygon
    // survives with its shape intact (relative to the master origin — both directions
    // recenter the figure). The vertices travel as invisible carrier segments/nodes plus
    // a polyfill record, so the re-import also contains those extra invisible sticks.
    void StkAndNodesExportImportPolygonRoundTrip()
    {
        QVector<QPointF> triangle { QPointF(0, 100), QPointF(70, 150), QPointF(-10, 180) };
        auto build_figure = [&triangle](StickFigureData &figure) {
            StickData *master = new StickData();
            master->my_line = QLineF(0, 0, 0, 100);
            master->pen.setWidthF(6.0);
            master->pen.setCapStyle(Qt::RoundCap);
            figure.stick_list.append(master);
            figure.master_stick = master;
            figure.current_stick = master;

            StickData *poly = new StickData();
            poly->stick_type = StickData::POLYGON;
            poly->my_line = QLineF(0, 100, 70, 150);
            poly->img_angle = float(-atan2(poly->my_line.dx(), poly->my_line.dy()) * 180.0 / M_PI);
            poly->parent = master;
            master->children.append(poly);
            QPen no_pen;
            no_pen.setStyle(Qt::NoPen);
            poly->pen = no_pen;
            poly->brush = QBrush(QColor(200, 30, 30));
            poly->z = 1;
            QTransform inverse = poly->PolygonTransform().inverted();
            for (const QPointF &v : triangle)
                poly->polygon_points.append(inverse.map(v));
            figure.stick_list.append(poly);
        };
        // valida la geometria reimportata confrontando i vertici RELATIVI all'origine
        // del master (il recentering trasla tutto rigidamente)
        auto check_import = [&triangle](StickFigureData *imported) {
            StickData *poly = nullptr;
            int polygons = 0;
            for (StickData *s : imported->stick_list) {
                if (s->stick_type == StickData::POLYGON) {
                    poly = s;
                    polygons++;
                }
            }
            QCOMPARE(polygons, 1);
            QCOMPARE(poly->polygon_points.count(), 3);
            QCOMPARE(poly->brush.color(), QColor(200, 30, 30));
            QPointF origin = imported->master_stick->my_line.p1();
            QTransform t = poly->PolygonTransform();
            for (int i = 0; i < 3; i++) {
                QPointF v = t.map(poly->polygon_points[i]) - origin;
                QVERIFY2(QLineF(v, triangle[i]).length() < 0.1,
                         qPrintable(QString("vertex %1 drifted: (%2,%3) vs (%4,%5)")
                                    .arg(i).arg(v.x()).arg(v.y())
                                    .arg(triangle[i].x()).arg(triangle[i].y())));
            }
        };

        QStringList warnings;
        QString error;

        StickFigureData stk_figure;
        build_figure(stk_figure);
        QString stk_path = stk_temp_dir.filePath("polygon_roundtrip.stk");
        QVERIFY2(StkFormat::ExportStk(stk_path, stk_figure, StkFormat::PIVOT5, &warnings, &error),
                 qPrintable(error));
        StickFigureData *stk_back = StkFormat::ImportStk(stk_path, QPointF(0, 0), &warnings, &error);
        QVERIFY2(stk_back, qPrintable(error));
        QCOMPARE(stk_back->stick_list.count(), 6); // master + skeleton + 3 carriers + polygon
        check_import(stk_back);
        delete stk_back;

        StickFigureData nodes_figure;
        build_figure(nodes_figure);
        QString nodes_path = stk_temp_dir.filePath("polygon_roundtrip.nodes");
        QVERIFY2(StkFormat::ExportNodes(nodes_path, nodes_figure, &warnings, &error),
                 qPrintable(error));
        StickFigureData *nodes_back = StkFormat::ImportNodes(nodes_path, QPointF(0, 0), &warnings, &error);
        QVERIFY2(nodes_back, qPrintable(error));
        QCOMPARE(nodes_back->stick_list.count(), 6);
        check_import(nodes_back);
        delete nodes_back;
    }

    // a MULTILINE exports to both formats as a chain of welded segments (one per path
    // edge, thickness = mean of the edge's two vertex widths); re-importing yields the
    // chain with the vertices in place
    void StkAndNodesExportMultilineChain()
    {
        QVector<QPointF> path { QPointF(0, 0), QPointF(30, 40), QPointF(80, 10), QPointF(120, 50) };
        auto build_figure = [&path](StickFigureData &figure) {
            StickData *multi = new StickData();
            multi->stick_type = StickData::MULTILINE;
            multi->my_line = QLineF(path.first(), path.last());
            multi->img_angle = float(-atan2(multi->my_line.dx(), multi->my_line.dy()) * 180.0 / M_PI);
            multi->pen.setWidthF(6.0);
            multi->pen.setCapStyle(Qt::RoundCap);
            QTransform inverse = multi->PolygonTransform().inverted();
            for (int i = 1; i < path.count() - 1; i++)
                multi->polygon_points.append(inverse.map(path[i]));
            multi->vertex_widths << 6.0f << 8.0f << 10.0f << 4.0f;
            multi->vertex_curvatures << 0.0f << 0.0f << 0.0f << 0.0f;
            figure.stick_list.append(multi);
            figure.master_stick = multi;
            figure.current_stick = multi;
        };
        // il reimport dà una catena di 3 segmenti: verifica che i giunti ricadano sui
        // vertici del percorso (relativi al primo giunto — il recentering trasla tutto)
        auto check_chain = [&path](StickFigureData *imported) {
            QCOMPARE(imported->stick_list.count(), 3);
            QPointF origin = imported->stick_list[0]->my_line.p1();
            for (int i = 0; i < 3; i++) {
                QCOMPARE(imported->stick_list[i]->stick_type, qint32(StickData::LINE));
                QPointF joint = imported->stick_list[i]->my_line.p2() - origin;
                QVERIFY2(QLineF(joint, path[i + 1]).length() < 0.1,
                         qPrintable(QString("joint %1 drifted").arg(i)));
            }
            // spessore del primo tratto = media delle larghezze dei suoi due vertici
            QVERIFY(qAbs(imported->stick_list[0]->pen.widthF() - 7.0) < 0.51); // .nodes arrotonda a int
        };

        QStringList warnings;
        QString error;

        StickFigureData stk_figure;
        build_figure(stk_figure);
        QString stk_path = stk_temp_dir.filePath("multiline_roundtrip.stk");
        QVERIFY2(StkFormat::ExportStk(stk_path, stk_figure, StkFormat::PIVOT5, &warnings, &error),
                 qPrintable(error));
        StickFigureData *stk_back = StkFormat::ImportStk(stk_path, QPointF(0, 0), &warnings, &error);
        QVERIFY2(stk_back, qPrintable(error));
        check_chain(stk_back);
        delete stk_back;

        StickFigureData nodes_figure;
        build_figure(nodes_figure);
        QString nodes_path = stk_temp_dir.filePath("multiline_roundtrip.nodes");
        QVERIFY2(StkFormat::ExportNodes(nodes_path, nodes_figure, &warnings, &error),
                 qPrintable(error));
        StickFigureData *nodes_back = StkFormat::ImportNodes(nodes_path, QPointF(0, 0), &warnings, &error);
        QVERIFY2(nodes_back, qPrintable(error));
        check_chain(nodes_back);
        delete nodes_back;

        // with a branch (30,40)->(30,100) (vertex_parents): both formats hang its segment off
        // the joint at (30,40), not off the end of the chain
        auto build_branched = [&build_figure](StickFigureData &figure) {
            build_figure(figure);
            StickData *multi = figure.stick_list.first();
            multi->polygon_points.append(multi->PolygonTransform().inverted().map(QPointF(30, 100)));
            multi->vertex_widths.insert(3, 5.0f);
            multi->vertex_curvatures << 0.0f;
            multi->vertex_parents = {-1, 0, 1, 1, 2}; // P1, (30,40), (80,10), branch, P2
        };
        auto check_branch = [](StickFigureData *imported) {
            QCOMPARE(imported->stick_list.count(), 4);
            QPointF origin = imported->stick_list[0]->my_line.p1();
            StickData *branch = nullptr;
            for (StickData *s : imported->stick_list)
                if (QLineF(s->my_line.p2() - origin, QPointF(30, 100)).length() < 0.1)
                    branch = s;
            QVERIFY2(branch, "the branch segment is missing");
            QVERIFY2(QLineF(branch->my_line.p1() - origin, QPointF(30, 40)).length() < 0.1,
                     "the branch does not start at its vertex");
            QVERIFY(branch->parent);
            QVERIFY2(QLineF(branch->parent->my_line.p2() - origin, QPointF(30, 40)).length() < 0.1,
                     "the branch hangs from the wrong joint");
        };
        StickFigureData stk_branched;
        build_branched(stk_branched);
        QString stk_branched_path = stk_temp_dir.filePath("multiline_branched.stk");
        QVERIFY2(StkFormat::ExportStk(stk_branched_path, stk_branched, StkFormat::PIVOT5, &warnings, &error),
                 qPrintable(error));
        StickFigureData *stk_branched_back = StkFormat::ImportStk(stk_branched_path, QPointF(0, 0), &warnings, &error);
        QVERIFY2(stk_branched_back, qPrintable(error));
        check_branch(stk_branched_back);
        delete stk_branched_back;
        StickFigureData nodes_branched;
        build_branched(nodes_branched);
        QString nodes_branched_path = stk_temp_dir.filePath("multiline_branched.nodes");
        QVERIFY2(StkFormat::ExportNodes(nodes_branched_path, nodes_branched, &warnings, &error),
                 qPrintable(error));
        StickFigureData *nodes_branched_back = StkFormat::ImportNodes(nodes_branched_path, QPointF(0, 0), &warnings, &error);
        QVERIFY2(nodes_branched_back, qPrintable(error));
        check_branch(nodes_branched_back);
        delete nodes_branched_back;

        QVERIFY(warnings.join(" ").contains("multi-line"));
    }

    // a Pivot "static" segment imports as a frozen stick, with no warning (plan §9.1)
    void StkImportStaticSampleFreezes()
    {
        QStringList warnings;
        QString error;
        StickFigureData *figure = StkFormat::ImportStk(
                    SamplePath("stk/three consecutive sticks with the middle of them being a static segment.stk"),
                    QPointF(0, 0), &warnings, &error);
        QVERIFY2(figure, qPrintable(error));
        QCOMPARE(figure->stick_list.count(), 3);
        QCOMPARE(figure->stick_list[1]->parent, figure->stick_list[0]);
        QCOMPARE(figure->stick_list[2]->parent, figure->stick_list[1]);
        QVERIFY(!figure->stick_list[0]->frozen);
        QVERIFY(figure->stick_list[1]->frozen);
        QVERIFY(!figure->stick_list[2]->frozen);
        QVERIFY(!warnings.join(" ").contains("static"));
        delete figure;
    }

    // StickData::frozen survives the native record (and its version gate), Clone(), and the three
    // foreign writers: Pivot 5 (flags bit 1 + a byte per segment), Pivot 2 (offset 21) and .nodes
    void FrozenStickRoundTripsEveryFormat()
    {
        StickData stick;
        stick.frozen = true;
        QByteArray bytes;
        {
            QDataStream out(&bytes, QIODevice::WriteOnly);
            out << stick;
        }
        StickData loaded;
        {
            QDataStream in(bytes);
            in >> loaded;
        }
        QVERIFY(loaded.frozen);
        StickData *clone = stick.Clone();
        QVERIFY(clone->frozen);
        delete clone;

        // a v13 record has no flag: it loads unfrozen, raised to the current version
        stick.version = 13;
        QByteArray old_bytes;
        {
            QDataStream out(&old_bytes, QIODevice::WriteOnly);
            out << stick;
        }
        QVERIFY(old_bytes.size() < bytes.size());
        StickData old_loaded;
        {
            QDataStream in(old_bytes);
            in >> old_loaded;
        }
        QVERIFY(!old_loaded.frozen);
        QCOMPARE(old_loaded.version, StickData::CURRENT_VERSION);

        // master -> frozen middle -> tip, z ascending so every writer keeps this order
        StickFigureData figure;
        QLineF lines[3] = { QLineF(100, 100, 100, 52), QLineF(100, 52, 140, 30), QLineF(140, 30, 180, 30) };
        for (int i = 0; i < 3; i++) {
            StickData *s = new StickData();
            s->my_line = lines[i];
            s->pen = QPen(QColor(0, 0, 0));
            s->pen.setWidthF(5.0);
            s->pen.setCapStyle(Qt::RoundCap);
            s->z = i / 100.0;
            s->frozen = (i == 1);
            s->parent = i > 0 ? figure.stick_list[i - 1] : nullptr;
            for (StickData *a = s->parent; a; a = a->parent)
                a->children.append(s);
            figure.stick_list.append(s);
        }
        figure.master_stick = figure.stick_list[0];

        auto check = [](StickFigureData *back, const QString &what) {
            QVERIFY2(back, qPrintable(what));
            QCOMPARE(back->stick_list.count(), 3);
            QVERIFY2(!back->stick_list[0]->frozen && back->stick_list[1]->frozen && !back->stick_list[2]->frozen,
                     qPrintable(what));
            delete back;
        };
        QStringList warnings;
        QString error;
        const QString pivot5 = stk_temp_dir.filePath("frozen5.stk");
        QVERIFY2(StkFormat::ExportStk(pivot5, figure, StkFormat::PIVOT5, &warnings, &error), qPrintable(error));
        QCOMPARE(quint8(InflateZlib(ReadFileBytes(pivot5).mid(1)).at(0)) & 0x02, 0); // static field present
        check(StkFormat::ImportStk(pivot5, QPointF(0, 0), &warnings, &error), "pivot 5: " + error);
        const QString pivot2 = stk_temp_dir.filePath("frozen2.stk");
        QVERIFY2(StkFormat::ExportStk(pivot2, figure, StkFormat::PIVOT2, &warnings, &error), qPrintable(error));
        check(StkFormat::ImportStk(pivot2, QPointF(0, 0), &warnings, &error), "pivot 2: " + error);
        const QString nodes = stk_temp_dir.filePath("frozen.nodes");
        QVERIFY2(StkFormat::ExportNodes(nodes, figure, &warnings, &error), qPrintable(error));
        check(StkFormat::ImportNodes(nodes, QPointF(0, 0), &warnings, &error), "nodes: " + error);
    }

    void StkImportRejectsCorruptFiles()
    {
        QStringList warnings;
        QString error;

        // wrong marker byte
        QVERIFY(!StkFormat::ImportStk(WriteTempFile("xjunkjunkjunk"), QPointF(0, 0), &warnings, &error));
        QVERIFY(!error.isEmpty());

        // 'z' marker but not a zlib stream
        QVERIFY(!StkFormat::ImportStk(WriteTempFile("z_not_zlib_data"), QPointF(0, 0), &warnings, &error));

        // unknown flag bits (bit 7 cleared)
        QByteArray bad_flags;
        bad_flags.append(char(0x3F));
        PutI32(bad_flags, 1);
        bad_flags.append(DefaultSegmentRecord());
        PutU16(bad_flags, 0);
        PutU16(bad_flags, 0);
        QVERIFY(!StkFormat::ImportStk(WriteModernStkFile(bad_flags), QPointF(0, 0), &warnings, &error));
        QVERIFY(error.contains("variant"));

        // absurd segment count
        QByteArray bad_count;
        bad_count.append(char(0xBF));
        PutI32(bad_count, 1000000000);
        QVERIFY(!StkFormat::ImportStk(WriteModernStkFile(bad_count), QPointF(0, 0), &warnings, &error));

        // forward parent reference
        QByteArray forward;
        forward.append(char(0xBF));
        PutI32(forward, 2);
        forward.append(DefaultSegmentRecord());
        PutU16(forward, 5); // segment 2 claims to hang off segment 5
        forward.append(DefaultSegmentRecord());
        PutU16(forward, 0);
        PutU16(forward, 0);
        QVERIFY(!StkFormat::ImportStk(WriteModernStkFile(forward), QPointF(0, 0), &warnings, &error));

        // truncated mid-segment
        QByteArray truncated;
        truncated.append(char(0xBF));
        PutI32(truncated, 2);
        truncated.append(DefaultSegmentRecord());
        QVERIFY(!StkFormat::ImportStk(WriteModernStkFile(truncated), QPointF(0, 0), &warnings, &error));
    }

    // flag bit 5 cleared (Pivot 5 dino.stk): each segment carries a u16 id and parents
    // name ids, so a parent may sit at a later file position than its id suggests
    void StkImportResolvesExplicitSegmentIds()
    {
        QStringList warnings;
        QString error;
        QByteArray ids;
        ids.append(char(0x9F)); // bit 5 cleared, every per-segment feature absent
        PutI32(ids, 3);
        PutU16(ids, 1);                        // segment 1: id 1
        ids.append(DefaultSegmentRecord());
        PutU16(ids, 1); PutU16(ids, 3);        // segment 2: parent id 1, id 3
        ids.append(DefaultSegmentRecord());
        PutU16(ids, 3); PutU16(ids, 2);        // segment 3: parent id 3 (= segment 2)
        ids.append(DefaultSegmentRecord());
        PutU16(ids, 0);
        PutU16(ids, 0);
        StickFigureData *figure = StkFormat::ImportStk(WriteModernStkFile(ids), QPointF(0, 0),
                                                       &warnings, &error);
        QVERIFY2(figure, qPrintable(error));
        QCOMPARE(figure->stick_list.count(), 3);
        QCOMPARE(figure->stick_list[1]->parent, figure->stick_list[0]);
        QCOMPARE(figure->stick_list[2]->parent, figure->stick_list[1]);
        delete figure;

        // a parent id not defined earlier (here: the segment's own id) is rejected
        QByteArray self;
        self.append(char(0x9F));
        PutI32(self, 2);
        PutU16(self, 1);
        self.append(DefaultSegmentRecord());
        PutU16(self, 2); PutU16(self, 2);
        self.append(DefaultSegmentRecord());
        PutU16(self, 0);
        PutU16(self, 0);
        QVERIFY(!StkFormat::ImportStk(WriteModernStkFile(self), QPointF(0, 0), &warnings, &error));
    }

    // .piv (docs/STK_IMPORT_EXPORT_PLAN.md §2.10): every figure of the first frame, posed as
    // there; figures joined in Pivot merge into one tree, z follows the draw order, unjoined
    // ones stay separate at their relative places. Raw payloads (first byte = version).
    // SAM_PIV_SAMPLES=<dir> also imports every real *.piv found there.
    void PivImportReadsFirstFrameFigures()
    {
        QStringList warnings;
        QString error;

        // Pivot 5: one 2-segment figure type, four instances. Object 1 (own lengths) hangs
        // from object 0's joint 1, object 2 from object 0's origin; object 3's join points
        // at a missing object, so it stays a separate figure. Draw order 1, 0, 3, 2.
        QByteArray v5;
        v5.append(char(5));
        PutI32(v5, 100); PutI32(v5, 100);
        PutU16(v5, 1);                          // background slots: only the implicit one
        PutU16(v5, 3);                          // figure slots: 2 built in + 1 stored
        v5.append(char(0xBF));                  // every optional per-segment field absent
        PutU16(v5, 2);
        PutU16(v5, 0); PutF32(v5, 10); PutF64(v5, 0); PutF32(v5, 2);
        PutU16(v5, 1); PutF32(v5, 10); PutF64(v5, M_PI / 2); PutF32(v5, 2);
        PutU16(v5, 0);                          // bends
        PutU16(v5, 0);                          // polyfills
        v5.append(char(3)); v5.append("Arm");
        PutI32(v5, 1);                          // frames
        PutU16(v5, 1); v5.append(char(0)); PutU16(v5, 0);
        PutU16(v5, 4);                          // objects
        PutI32(v5, 1); PutU16(v5, 2); PutF32(v5, 2.0f); PutI32(v5, 0); v5.append(char(0));
        PutF64(v5, 0); PutF64(v5, M_PI / 2); PutF32(v5, 50); PutF32(v5, 50);
        PutU16(v5, 0); PutU16(v5, 0); v5.append(char(0));
        PutI32(v5, 2); PutU16(v5, 2); PutF32(v5, 1.0f); PutI32(v5, 0); v5.append(char(0));
        PutF64(v5, 0); PutF64(v5, 0); PutF32(v5, 70); PutF32(v5, 50);
        PutU16(v5, 1); PutF32(v5, 5); PutF32(v5, 5);
        PutU16(v5, 0); v5.append(char(1)); PutU16(v5, 0); PutU16(v5, 1);
        PutI32(v5, 3); PutU16(v5, 2); PutF32(v5, 1.0f); PutI32(v5, 0); v5.append(char(0));
        PutF64(v5, M_PI); PutF64(v5, M_PI); PutF32(v5, 50); PutF32(v5, 50);
        PutU16(v5, 0); PutU16(v5, 0); v5.append(char(1)); PutU16(v5, 0); PutU16(v5, 0);
        PutI32(v5, 4); PutU16(v5, 2); PutF32(v5, 1.0f); PutI32(v5, 0); v5.append(char(0));
        PutF64(v5, 0); PutF64(v5, 0); PutF32(v5, 80); PutF32(v5, 80);
        PutU16(v5, 0); PutU16(v5, 0); v5.append(char(1)); PutU16(v5, 9); PutU16(v5, 1);
        PutU16(v5, 1); PutU16(v5, 0); PutU16(v5, 3); PutU16(v5, 2); // draw order
        QList<StickFigureData *> figures = StkFormat::ImportPiv(WriteTempFile(v5), QPointF(0, 0),
                                                                &warnings, &error);
        QVERIFY2(figures.count() == 2, qPrintable(error));
        const StickFigureData *merged = figures[0];                    // objects 0, 1, 2
        QCOMPARE(merged->name, QString("Arm"));
        QCOMPARE(merged->stick_list.count(), 6);
        QCOMPARE(merged->master_stick, merged->stick_list[0]);
        QCOMPARE(merged->stick_list[0]->my_line.length(), 20.0);       // scale 2
        QCOMPARE(merged->stick_list[1]->pen.widthF(), 4.0);
        QCOMPARE(merged->stick_list[2]->my_line.length(), 5.0);        // own lengths
        QCOMPARE(merged->stick_list[2]->parent, merged->stick_list[0]); // hangs from joint 1
        QVERIFY(!merged->stick_list[2]->stepchild);
        QCOMPARE(merged->stick_list[3]->parent, merged->stick_list[2]);
        QVERIFY(merged->stick_list[0]->children.contains(merged->stick_list[3]));
        QCOMPARE(merged->stick_list[4]->parent, merged->master_stick); // hangs from the origin
        QVERIFY(merged->stick_list[4]->stepchild);
        QCOMPARE(merged->stick_list[2]->my_line.p1(), merged->stick_list[0]->my_line.p2());
        QVERIFY(merged->stick_list[2]->z < merged->stick_list[0]->z);  // object 1 drawn first
        QVERIFY(merged->stick_list[0]->z < figures[1]->master_stick->z);
        QVERIFY(figures[1]->master_stick->z < merged->stick_list[4]->z); // object 2 drawn last
        QPointF gap = figures[1]->master_stick->my_line.p1() - merged->master_stick->my_line.p1();
        QCOMPARE(gap, QPointF(30, 30));                                // relative places kept
        QVERIFY(warnings.join("\n").contains("could not be resolved"));
        qDeleteAll(figures);

        // Pivot 4: colourless figure coloured by its instance; extra frames are reported
        warnings.clear();
        QByteArray v4;
        v4.append(char(4));
        PutI32(v4, 100); PutI32(v4, 100);
        v4.append(char(1));                     // background slots
        PutU16(v4, 3);
        v4.append(char(1));                     // one segment, 24-byte record
        v4.append(char(0)); v4.append(char(1)); PutU16(v4, 0);
        PutF32(v4, 10); PutF64(v4, 0); PutF32(v4, 3);
        v4.append(char(0)); v4.append(char(0)); PutU16(v4, 0);
        v4.append(char(1)); v4.append("L");
        PutI32(v4, 2);                          // frames
        PutU16(v4, 1); v4.append(char(0));
        PutU16(v4, 1);
        PutI32(v4, 1); PutU16(v4, 2); PutF32(v4, 1.0f); PutI32(v4, 0x00302010); v4.append(char(0));
        PutF64(v4, 0); PutF32(v4, 0); PutF32(v4, 0);
        v4.append(char(0)); v4.append(char(0));
        PutU16(v4, 0);
        figures = StkFormat::ImportPiv(WriteTempFile(v4), QPointF(0, 0), &warnings, &error);
        QVERIFY2(figures.count() == 1, qPrintable(error));
        QCOMPARE(figures[0]->master_stick->pen.color(), QColor(0x10, 0x20, 0x30));
        QVERIFY(warnings.join("\n").contains("first of the 2 frames"));
        qDeleteAll(figures);

        // a truncated file is refused
        figures = StkFormat::ImportPiv(WriteTempFile(v4.left(40)), QPointF(0, 0), &warnings, &error);
        QVERIFY(figures.isEmpty());

        const QString samples = qEnvironmentVariable("SAM_PIV_SAMPLES");
        if (!samples.isEmpty()) {
            const QStringList files = QDir(samples).entryList({"*.piv"}, QDir::Files);
            QVERIFY(!files.isEmpty());
            for (const QString &name : files) {
                warnings.clear();
                figures = StkFormat::ImportPiv(QDir(samples).filePath(name), QPointF(0, 0), &warnings, &error);
                QVERIFY2(!figures.isEmpty(), qPrintable(name + ": " + error));
                qInfo() << name << figures.count() << "figures;" << warnings;
                qDeleteAll(figures);
            }
        }
    }

    // pins the writer to the exact byte layout Pivot produced for the same content
    void StkExportMatchesPivotBytes()
    {
        StickFigureData figure;
        StickData *stick = new StickData();
        stick->my_line = QLineF(100, 100, 100, 52); // straight up, length 48
        stick->stick_type = StickData::LINE;
        stick->pen = QPen(QColor(0, 0, 0));
        stick->pen.setWidthF(6.0);
        stick->pen.setCapStyle(Qt::RoundCap);
        figure.stick_list.append(stick);
        figure.master_stick = stick;

        QStringList warnings;
        QString error;
        QString out_path = stk_temp_dir.filePath("pin_modern.stk");
        QVERIFY2(StkFormat::ExportStk(out_path, figure, StkFormat::PIVOT5, &warnings, &error),
                 qPrintable(error));

        QByteArray exported = ReadFileBytes(out_path);
        QByteArray sample = ReadFileBytes(SamplePath("stk/single stick.stk"));
        QCOMPARE(quint8(exported.at(0)), quint8(0x7A));
        QCOMPARE(InflateZlib(exported.mid(1)), InflateZlib(sample.mid(1)));
        QVERIFY(warnings.isEmpty());
    }

    // Neither foreign format has a fill beyond a flat colour, so a gradient/pattern/image
    // one is dropped on export — but to its FIRST STOP (or the tile's average), never to
    // QBrush::color(), which is an unset black for those styles and would silently blacken
    // the figure. Both exporters warn once with the count.
    void ForeignExportFlattensNonSolidFillsAndWarns()
    {
        StickFigureData figure;
        StickData *master = new StickData();
        master->my_line = QLineF(100, 100, 100, 60);
        master->stick_type = StickData::LINE;
        master->pen = QPen(QColor(0, 0, 0), 4.0);
        figure.stick_list.append(master);
        figure.master_stick = master;

        // riempimento a gradiente: il primo stop è verde, QBrush::color() sarebbe nero
        QLinearGradient gradient(QPointF(0, 0), QPointF(1, 0));
        gradient.setCoordinateMode(QGradient::ObjectMode);
        gradient.setStops({ QGradientStop(0.0, QColor(0, 200, 0)),
                            QGradientStop(1.0, QColor(0, 0, 200)) });
        StickData *filled = new StickData();
        filled->my_line = QLineF(100, 60, 100, 20);
        filled->stick_type = StickData::CIRCLE;
        filled->pen = QPen(QColor(0, 0, 0), 2.0);
        filled->brush = QBrush(gradient);
        filled->img_w_scale = 1;
        filled->parent = master;
        filled->z = 0.01;
        figure.stick_list.append(filled);

        for (int variant = 0; variant < 2; variant++) {
            QStringList warnings;
            QString error;
            const bool nodes = (variant == 1);
            const QString out_path = stk_temp_dir.filePath(nodes ? "flat_fill.nodes"
                                                                 : "flat_fill.stk");
            QVERIFY2(nodes ? StkFormat::ExportNodes(out_path, figure, &warnings, &error)
                           : StkFormat::ExportStk(out_path, figure, StkFormat::PIVOT5,
                                                  &warnings, &error),
                     qPrintable(error));
            QVERIFY(warnings.filter("flat color").count() == 1);
        }

        // e il colore appiattito è davvero il primo stop, non il nero di default
        QStringList warnings;
        QString error;
        const QString round_trip = stk_temp_dir.filePath("flat_fill_back.stk");
        QVERIFY2(StkFormat::ExportStk(round_trip, figure, StkFormat::PIVOT5, &warnings, &error),
                 qPrintable(error));
        StickFigureData *back = StkFormat::ImportStk(round_trip, QPointF(0, 0), &warnings, &error);
        QVERIFY2(back != nullptr, qPrintable(error));
        bool found_green = false;
        for (StickData *stick : back->stick_list)
            if (stick->brush.style() != Qt::NoBrush && stick->brush.color() == QColor(0, 200, 0))
                found_green = true;
        QVERIFY(found_green);
        delete back; // ~StickFigureData() owns stick_list (come negli altri test di import)

        // il nativo invece non appiattisce nulla: stesso StickData, gradiente intatto
        QByteArray bytes;
        {
            QDataStream out(&bytes, QIODevice::WriteOnly);
            out << *filled;
        }
        StickData native;
        {
            QDataStream in(&bytes, QIODevice::ReadOnly);
            in >> native;
        }
        QCOMPARE(native.brush.style(), Qt::LinearGradientPattern);
    }

    void StkExportImportRoundTrip()
    {
        StickFigureData figure;
        StickData *master = new StickData();
        master->my_line = QLineF(200, 200, 200, 150);
        master->stick_type = StickData::LINE;
        master->pen = QPen(QColor(200, 30, 30));
        master->pen.setWidthF(6.0);
        master->pen.setCapStyle(Qt::RoundCap);
        master->z = 0.00;
        figure.stick_list.append(master);
        figure.master_stick = master;

        StickData *circle = new StickData();
        circle->my_line = QLineF(200, 150, 200, 100);
        circle->stick_type = StickData::CIRCLE;
        circle->pen = QPen(QColor(0, 0, 0));
        circle->pen.setWidthF(4.0);
        circle->brush = QBrush(Qt::white);
        circle->img_w_scale = 1;
        circle->parent = master;
        circle->z = 0.01;
        figure.stick_list.append(circle);

        StickData *step = new StickData();
        step->my_line = QLineF(200, 200, 250, 200);
        step->stick_type = StickData::LINE;
        step->pen = QPen(QColor(30, 30, 200));
        step->pen.setWidthF(3.0);
        step->pen.setCapStyle(Qt::SquareCap);
        step->parent = master;
        step->stepchild = true;
        step->z = 0.02;
        figure.stick_list.append(step);

        StickData *rect = new StickData();
        rect->my_line = QLineF(200, 100, 240, 80);
        rect->stick_type = StickData::RECT;
        rect->pen = QPen(QColor(20, 120, 20));
        rect->brush = QBrush(QColor(20, 120, 20));
        rect->img_w_scale = 12;
        rect->parent = circle;
        rect->z = 0.03;
        figure.stick_list.append(rect);

        QStringList export_warnings;
        QString error;
        QString out_path = stk_temp_dir.filePath("roundtrip.stk");
        QVERIFY2(StkFormat::ExportStk(out_path, figure, StkFormat::PIVOT5, &export_warnings, &error),
                 qPrintable(error));
        QVERIFY(export_warnings.join(" ").contains("plain Pivot segments")); // the RECT

        // reimport centered on the original bounding box so coordinates line up
        QRectF bounds(QPointF(200, 80), QPointF(250, 200));
        QStringList import_warnings;
        StickFigureData *loaded = StkFormat::ImportStk(out_path, bounds.center(),
                                                       &import_warnings, &error);
        QVERIFY2(loaded, qPrintable(error));
        QCOMPARE(loaded->stick_list.count(), 4);
        for (int i = 0; i < 4; i++) {
            QVERIFY2(QLineF(loaded->stick_list[i]->my_line.p1(), figure.stick_list[i]->my_line.p1()).length() < 1e-3
                     && QLineF(loaded->stick_list[i]->my_line.p2(), figure.stick_list[i]->my_line.p2()).length() < 1e-3,
                     qPrintable(QStringLiteral("stick %1 moved").arg(i)));
        }
        QCOMPARE(loaded->stick_list[0]->stick_type, qint32(StickData::LINE));
        QCOMPARE(loaded->stick_list[0]->pen.color(), QColor(200, 30, 30));
        QCOMPARE(loaded->stick_list[1]->stick_type, qint32(StickData::CIRCLE));
        QCOMPARE(loaded->stick_list[1]->brush.color(), QColor(Qt::white));
        QVERIFY(loaded->stick_list[2]->stepchild);
        QCOMPARE(loaded->stick_list[2]->pen.capStyle(), Qt::SquareCap);
        // the RECT degrades to a square-capped line of the same width
        QCOMPARE(loaded->stick_list[3]->stick_type, qint32(StickData::LINE));
        QCOMPARE(loaded->stick_list[3]->pen.capStyle(), Qt::SquareCap);
        QCOMPARE(loaded->stick_list[3]->pen.widthF(), 12.0);
        delete loaded;
    }

    void StkImportV2Files()
    {
        QStringList warnings;
        QString error;

        StickFigureData *plain = StkFormat::ImportStk(SamplePath("stk/v2/single stick.stk"),
                                                      QPointF(0, 0), &warnings, &error);
        QVERIFY2(plain, qPrintable(error));
        QCOMPARE(plain->stick_list.count(), 1);
        QCOMPARE(plain->stick_list[0]->stick_type, qint32(StickData::LINE));
        QCOMPARE(plain->stick_list[0]->pen.widthF(), 5.0);
        // v2 angles live in [0, 2pi) but must decode to the same direction: straight up
        QVERIFY(qAbs(plain->stick_list[0]->my_line.dx()) < 1e-3);
        QVERIFY(plain->stick_list[0]->my_line.dy() < 0);
        QVERIFY(qAbs(plain->stick_list[0]->my_line.length() - 48.0) < 1e-3);
        delete plain;

        StickFigureData *stickman = StkFormat::ImportStk(
                    SamplePath("stk/v2/basic stickman with a torso two arms two legs and a round head.stk"),
                    QPointF(0, 0), &warnings, &error);
        QVERIFY2(stickman, qPrintable(error));
        QCOMPARE(stickman->stick_list.count(), 6);
        QCOMPARE(stickman->stick_list[1]->parent, stickman->master_stick); // arm at the neck
        QCOMPARE(stickman->stick_list[3]->stick_type, qint32(StickData::CIRCLE)); // the head
        QVERIFY(stickman->stick_list[4]->stepchild); // legs at the origin
        QVERIFY(stickman->stick_list[5]->stepchild);
        QCOMPARE(stickman->stick_list[0]->pen.widthF(), 15.0);
        delete stickman;

        warnings.clear();
        StickFigureData *chain = StkFormat::ImportStk(
                    SamplePath("stk/v2/three consecutive sticks with the middle of them being a static segment.stk"),
                    QPointF(0, 0), &warnings, &error);
        QVERIFY2(chain, qPrintable(error));
        QCOMPARE(chain->stick_list.count(), 3);
        QCOMPARE(chain->stick_list[2]->parent, chain->stick_list[1]);
        QVERIFY(chain->stick_list[1]->frozen && !chain->stick_list[0]->frozen && !chain->stick_list[2]->frozen);
        delete chain;
    }

    void StkImportRejectsCorruptV2()
    {
        QStringList warnings;
        QString error;
        QByteArray valid = ReadFileBytes(SamplePath("stk/v2/single stick.stk"));

        // size not matching 2 + 24*count
        QVERIFY(!StkFormat::ImportStk(WriteTempFile(valid + char(0)), QPointF(0, 0), &warnings, &error));

        // non-sequential segment id
        QByteArray bad_id = valid;
        bad_id[3] = char(2); // id u16 low byte at record offset 1
        QVERIFY(!StkFormat::ImportStk(WriteTempFile(bad_id), QPointF(0, 0), &warnings, &error));

        // parent joint referencing itself/forward
        QByteArray bad_parent = valid;
        bad_parent[2] = char(1); // parent u8 of segment 1 must be 0
        QVERIFY(!StkFormat::ImportStk(WriteTempFile(bad_parent), QPointF(0, 0), &warnings, &error));
    }

    void StkExportV2MatchesPivotBytesAndLimits()
    {
        StickFigureData figure;
        StickData *stick = new StickData();
        stick->my_line = QLineF(100, 100, 100, 52); // straight up, length 48
        stick->stick_type = StickData::LINE;
        stick->pen = QPen(QColor(0, 0, 0));
        stick->pen.setWidthF(5.0);
        stick->pen.setCapStyle(Qt::RoundCap);
        figure.stick_list.append(stick);
        figure.master_stick = stick;

        QStringList warnings;
        QString error;
        QString out_path = stk_temp_dir.filePath("pin_v2.stk");
        QVERIFY2(StkFormat::ExportStk(out_path, figure, StkFormat::PIVOT2, &warnings, &error),
                 qPrintable(error));
        QCOMPARE(ReadFileBytes(out_path), ReadFileBytes(SamplePath("stk/v2/single stick.stk")));

        // the u8 count/parent fields cap the v2 format at 255 sticks
        StickFigureData big;
        StickData *big_master = new StickData();
        big_master->my_line = QLineF(0, 0, 0, 50);
        big.stick_list.append(big_master);
        big.master_stick = big_master;
        for (int i = 0; i < 255; i++) {
            StickData *child = new StickData();
            child->my_line = QLineF(0, 50, 10, 60);
            child->parent = big_master;
            big.stick_list.append(child);
        }
        QVERIFY(!StkFormat::ExportStk(stk_temp_dir.filePath("too_big.stk"), big,
                                      StkFormat::PIVOT2, &warnings, &error));
        QVERIFY(error.contains("255"));
    }

    void NodesImportZedStickman()
    {
        QStringList warnings;
        QString error;
        StickFigureData *figure = StkFormat::ImportNodes(SamplePath("nodes/Zed-Stickman.nodes"),
                                                         QPointF(0, 0), &warnings, &error);
        QVERIFY2(figure, qPrintable(error));
        QCOMPARE(figure->stick_list.count(), 91); // 92 nodes minus the pure-joint root
        QCOMPARE(figure->master_stick, figure->stick_list[0]);
        QCOMPARE(figure->master_stick->children.count(), 90); // ancestor of everything

        int origin_stepchildren = 0, circles = 0, trapezoids = 0;
        for (StickData *stick : figure->stick_list) {
            if (stick->stepchild && stick->parent == figure->master_stick)
                origin_stepchildren++;
            if (stick->stick_type == StickData::CIRCLE)
                circles++;
            if (stick->stick_type == StickData::TRAPEZOID)
                trapezoids++;
        }
        QCOMPARE(origin_stepchildren, 2); // the root had 3 children: master + 2
        QCOMPARE(circles, 1);
        QCOMPARE(trapezoids, 10); // the 10 triangle nodes

        // Stick Nodes is y up: the head (the one circle, a type-2 node at the file's highest y)
        // must come out on TOP, i.e. at the smallest scene y, and filled (not hollow)
        StickData *head = nullptr;
        double top = 1e9;
        for (StickData *stick : figure->stick_list) {
            if (stick->stick_type == StickData::CIRCLE)
                head = stick;
            top = qMin(top, qMin(stick->my_line.p1().y(), stick->my_line.p2().y()));
        }
        QVERIFY(head != nullptr);
        QCOMPARE(head->my_line.p2().y(), top);
        QVERIFY(head->brush.style() != Qt::NoBrush);

        // header scale 1.5 applied to geometry and thickness (node 1: len 132.73, th 50)
        QVERIFY(qAbs(figure->master_stick->my_line.length() - 132.7297 * 1.5) < 0.5);
        QVERIFY(qAbs(figure->master_stick->pen.widthF() - 50 * 1.5) < 1e-6);

        int frozen = 0;
        for (StickData *stick : figure->stick_list)
            frozen += stick->frozen ? 1 : 0;
        QCOMPARE(frozen, 72); // the static nodes

        QString joined = warnings.join(" ");
        QVERIFY(!joined.contains("static"));
        QVERIFY(joined.contains("33 stretchy"));
        delete figure;
    }

    void NodesExportRoundTrip()
    {
        // line + white circle + origin-stepchild + taper, deliberately listing the
        // master NOT first in draw order (z) to exercise the draw_order ranks
        StickFigureData figure;
        StickData *master = new StickData();
        master->my_line = QLineF(300, 300, 300, 250);
        master->stick_type = StickData::LINE;
        master->pen = QPen(QColor(10, 20, 30));
        master->pen.setWidthF(6.0);
        master->pen.setCapStyle(Qt::RoundCap);
        master->z = 0.02; // drawn ABOVE the circle
        figure.stick_list.append(master);
        figure.master_stick = master;

        StickData *circle = new StickData();
        circle->my_line = QLineF(300, 250, 300, 200);
        circle->stick_type = StickData::CIRCLE;
        circle->pen = QPen(QColor(0, 0, 0));
        circle->pen.setWidthF(4.0);
        circle->brush = QBrush(Qt::white);
        circle->img_w_scale = 1;
        circle->parent = master;
        circle->z = 0.01;
        figure.stick_list.append(circle);

        StickData *step = new StickData();
        step->my_line = QLineF(300, 300, 350, 310);
        step->stick_type = StickData::LINE;
        step->pen = QPen(QColor(200, 10, 10, 128)); // semi-transparent
        step->pen.setWidthF(3.0);
        step->pen.setCapStyle(Qt::SquareCap);
        step->parent = master;
        step->stepchild = true;
        step->z = 0.03;
        figure.stick_list.append(step);

        StickData *taper = new StickData();
        taper->my_line = QLineF(300, 200, 340, 180);
        taper->stick_type = StickData::TAPER;
        taper->pen = QPen(QColor(20, 120, 20));
        taper->brush = QBrush(QColor(20, 120, 20));
        taper->img_w_scale = 14;
        taper->img_h_scale = 6;
        taper->parent = circle;
        taper->z = 0.04;
        figure.stick_list.append(taper);

        QStringList export_warnings;
        QString error;
        QString out_path = stk_temp_dir.filePath("roundtrip.nodes");
        QVERIFY2(StkFormat::ExportNodes(out_path, figure, &export_warnings, &error),
                 qPrintable(error));

        // the payload must be the newest dialect: bare zlib, v403 b72 little-endian
        QByteArray payload = InflateZlib(ReadFileBytes(out_path));
        QVERIFY(payload.size() > 12);
        QCOMPARE(qFromLittleEndian<qint32>(reinterpret_cast<const uchar *>(payload.constData())), 403);
        QCOMPARE(qFromLittleEndian<qint32>(reinterpret_cast<const uchar *>(payload.constData()) + 4), 72);

        QRectF bounds(QPointF(300, 180), QPointF(350, 310));
        QStringList import_warnings;
        StickFigureData *loaded = StkFormat::ImportNodes(out_path, bounds.center(),
                                                         &import_warnings, &error);
        QVERIFY2(loaded, qPrintable(error));
        QCOMPARE(loaded->stick_list.count(), 4);
        QCOMPARE(loaded->master_stick, loaded->stick_list[0]); // master survives z-reordering

        // .nodes files are depth-first pre-order, so the reimported list order is
        // master, circle, taper, then the origin-stepchild
        const int original_index[4] = {0, 1, 3, 2};
        for (int i = 0; i < 4; i++) {
            StickData *expected = figure.stick_list[original_index[i]];
            StickData *actual = loaded->stick_list[i];
            QVERIFY2(QLineF(actual->my_line.p1(), expected->my_line.p1()).length() < 1e-2
                     && QLineF(actual->my_line.p2(), expected->my_line.p2()).length() < 1e-2,
                     qPrintable(QStringLiteral("stick %1 moved").arg(i)));
        }
        StickData *loaded_master = loaded->stick_list[0];
        StickData *loaded_circle = loaded->stick_list[1];
        StickData *loaded_taper = loaded->stick_list[2];
        StickData *loaded_step = loaded->stick_list[3];
        // draw order came through the draw_order_index ranks, not the file order
        QVERIFY(loaded_circle->z < loaded_master->z);
        QVERIFY(loaded_master->z < loaded_step->z);
        QVERIFY(loaded_step->z < loaded_taper->z);
        QCOMPARE(loaded_master->pen.color(), QColor(10, 20, 30));
        QCOMPARE(loaded_master->pen.capStyle(), Qt::RoundCap);
        QCOMPARE(loaded_circle->stick_type, qint32(StickData::CIRCLE));
        QCOMPARE(loaded_circle->brush.color(), QColor(Qt::white));
        QCOMPARE(loaded_circle->pen.color(), QColor(0, 0, 0)); // outline color kept
        QVERIFY(loaded_step->stepchild);
        QCOMPARE(loaded_step->pen.color(), QColor(200, 10, 10, 128)); // alpha as-is
        QCOMPARE(loaded_step->pen.capStyle(), Qt::FlatCap); // a .nodes flat segment has no cap
        QCOMPARE(loaded_taper->stick_type, qint32(StickData::TAPER)); // rounded trapezoid
        QCOMPARE(loaded_taper->img_w_scale, 14.0f);
        QCOMPARE(loaded_taper->img_h_scale, 6.0f);
        delete loaded;
    }

    void NodesExportZedRoundTrip()
    {
        QStringList warnings;
        QString error;
        StickFigureData *zed = StkFormat::ImportNodes(SamplePath("nodes/Zed-Stickman.nodes"),
                                                      QPointF(500, 400), &warnings, &error);
        QVERIFY2(zed, qPrintable(error));

        QString out_path = stk_temp_dir.filePath("zed_reexport.nodes");
        QStringList export_warnings;
        QVERIFY2(StkFormat::ExportNodes(out_path, *zed, &export_warnings, &error),
                 qPrintable(error));

        // recompute the exported figure's bounding box center so coordinates line up
        QRectF bounds;
        for (StickData *stick : zed->stick_list) {
            QRectF box = QRectF(stick->my_line.p1(), stick->my_line.p2()).normalized();
            bounds = bounds.isNull() ? box : bounds.united(box);
        }
        QStringList import_warnings;
        StickFigureData *reloaded = StkFormat::ImportNodes(out_path, bounds.center(),
                                                           &import_warnings, &error);
        QVERIFY2(reloaded, qPrintable(error));
        QCOMPARE(reloaded->stick_list.count(), zed->stick_list.count());
        double worst = 0;
        for (int i = 0; i < zed->stick_list.count(); i++) {
            worst = qMax(worst, double(QLineF(reloaded->stick_list[i]->my_line.p2(),
                                              zed->stick_list[i]->my_line.p2()).length()));
        }
        QVERIFY2(worst < 0.75, qPrintable(QStringLiteral("worst endpoint drift %1 px").arg(worst)));
        delete zed;
        delete reloaded;
    }

    void NodesImportRejectsCorruptFiles()
    {
        QStringList warnings;
        QString error;

        // truncated real file
        QByteArray zed = ReadFileBytes(SamplePath("nodes/Zed-Stickman.nodes"));
        QVERIFY(!StkFormat::ImportNodes(WriteTempFile(zed.left(100)), QPointF(0, 0), &warnings, &error));
        QVERIFY(!error.isEmpty());

        // implausible version and not a zlib stream either
        QVERIFY(!StkFormat::ImportNodes(WriteTempFile("GARBAGEGARBAGEGARBAGE"), QPointF(0, 0), &warnings, &error));

        // node-count bomb: valid v224 header + root whose child_count is enormous
        QByteArray bomb = zed.left(12 + 55); // header + root node, all fields genuine
        for (int i = 0; i < 4; i++)          // overwrite the root's trailing child_count (BE)
            bomb[12 + 51 + i] = char((quint32(1000000) >> (8 * (3 - i))) & 0xFF);
        QVERIFY(!StkFormat::ImportNodes(WriteTempFile(bomb), QPointF(0, 0), &warnings, &error));
    }

    // Draw-mode brush spacing is measured along the WHOLE stroke, not per mouse-move event:
    // painting the same drag at 400% spacing must cover visibly less than at 25%. Before
    // MyView::draw_dab_carry every mouse-move stamped a dab at its own start point (moves are
    // only a few pixels apart), so any spacing above ~100% painted the same stroke as a much
    // lower one — the spinbox went over 100% but nothing changed.
    void BrushSpacingScalesDabCountAlongStroke()
    {
        AddFrame();
        view->resize(800, 600);
        // painted (non-transparent) canvas pixels left by one identical drag at a given spacing;
        // a fresh stick per run, since ExitDrawMode() bakes the stroke into the stick's image
        auto paint = [this](int spacing)->int{
            StickData *stick = DrawStick(QPointF(100, 100), QPointF(100, 200));
            view->EnterDrawMode(stick, false);
            view->draw_brush_size = 10;
            view->draw_brush_hardness = 100;   // hard edge: coverage is the dab count, not the feather
            view->draw_brush_spacing = spacing;
            QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                              view->mapFromScene(QPointF(200, 300)));
            for (int x = 205; x <= 400; x += 5)
                QTest::mouseMove(view->viewport(), view->mapFromScene(QPointF(x, 300)));
            QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                                view->mapFromScene(QPointF(400, 300)));
            int painted = 0;
            const QImage &canvas = *view->draw_canvas;
            for (int y = 0; y < canvas.height(); y++)
                for (int x = 0; x < canvas.width(); x++)
                    if (qAlpha(canvas.pixel(x, y)) != 0)
                        painted++;
            view->ExitDrawMode();
            return painted;
        };

        int dense = paint(25);
        int sparse = paint(400);
        QVERIFY2(dense > 0, "the drag painted nothing at all");
        QVERIFY2(sparse * 2 < dense, qPrintable(QStringLiteral("spacing ignored: %1 px at 400% vs "
                                                              "%2 px at 25%").arg(sparse).arg(dense)));
        view->draw_brush_spacing = 25;
        view->SetTool(NOTOOL);
    }

    // The pixel selection ignores the stick's rotation: on a turned freehand stick (whose canvas
    // is painted turned with it) an upright rectangle drag selects pixels that show as that same
    // upright rectangle. It used to be built along the canvas axes, so it (and its transform box)
    // came out turned with the stick, unlike its own rubber-band preview.
    void PixelRectSelectionStaysUprightOnATurnedStick()
    {
        AddFrame();
        view->resize(800, 600);
        StickData *stick = DrawStick(QPointF(100, 100), QPointF(200, 160)); // a turned stick
        view->EnterDrawMode(stick, false);
        view->SetDrawTool(MyView::DT_SEL_RECT);
        const QRectF dragged(QPointF(250, 200), QPointF(350, 260));
        QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                          view->mapFromScene(dragged.topLeft()));
        QTest::mouseMove(view->viewport(), view->mapFromScene(dragged.center()));
        QTest::mouseMove(view->viewport(), view->mapFromScene(dragged.bottomRight()));
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                            view->mapFromScene(dragged.bottomRight()));
        // where a canvas pixel is shown, as in DrawModeUnderAnInheritedGlobalTransform
        const QImage &canvas = *view->draw_canvas;
        QTransform shown = QTransform::fromTranslate(-canvas.width() / 2.0, -canvas.height() / 2.0);
        QTransform frame = stick->ShapeFrame();
        frame.rotate(stick->img_angle_offset);
        frame.translate(stick->img_offset.x(), stick->img_offset.y());
        const qreal unit_per_px = stick->my_line.length() * stick->img_w_scale / canvas.width();
        frame.scale(unit_per_px, unit_per_px);
        shown *= frame;
        QPainterPath outline;
        outline.addRegion(view->draw_selection);
        const QRectF on_screen = shown.map(outline).boundingRect();
        QVERIFY2(!on_screen.isEmpty(), "the drag selected nothing");
        const qreal tolerance = 3.0; // whole viewport pixels, plus the pixel staircase of the edges
        QVERIFY2(qAbs(on_screen.left() - dragged.left()) < tolerance &&
                 qAbs(on_screen.top() - dragged.top()) < tolerance &&
                 qAbs(on_screen.right() - dragged.right()) < tolerance &&
                 qAbs(on_screen.bottom() - dragged.bottom()) < tolerance,
                 qPrintable(QStringLiteral("selection shown at (%1,%2 %3x%4), dragged (250,200 100x60)")
                            .arg(on_screen.left()).arg(on_screen.top())
                            .arg(on_screen.width()).arg(on_screen.height())));
        view->ExitDrawMode();
        view->SetTool(NOTOOL);
    }

    // The whole freehand flow with the Widget's "no freehand selected" hook wired in: creating a
    // freehand with its tool, then a lasso pixel selection, then re-entering through the "Edit
    // drawing" button must all stay in draw mode, and the lasso must select a lasso shape.
    void FreehandFlowKeepsDrawModeForPixelSelection()
    {
        AddFrame();
        view->resize(800, 600);
        // widget.cpp, draw panel: the scene selectionChanged hook, verbatim minus the panel buttons
        QMetaObject::Connection hook = connect(scene, &QGraphicsScene::selectionChanged, view, [this]{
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
            view->ExitDrawMode();
            cs = current();
            if(cs != nullptr && cs->stick_type == StickData::FREEHAND)
                return;
            anim->UpdateTab(cs != nullptr ? cs->stick_type : -1);
        }, Qt::QueuedConnection);
        struct Disconnect { QMetaObject::Connection c; ~Disconnect() { QObject::disconnect(c); } } guard{hook};
        auto click = [this](QPointF at) {
            QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(at));
        };
        auto drag = [this](const QList<QPointF> &path) {
            QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(path.first()));
            for (const QPointF &p : path)
                QTest::mouseMove(view->viewport(), view->mapFromScene(p));
            QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(path.last()));
        };

        view->SetTool(DRAWFREEHAND);
        click(QPointF(100, 100));
        click(QPointF(160, 200));
        QCoreApplication::processEvents();               // run the queued hook
        QVERIFY2(view->draw_mode, "creating a freehand left draw mode");
        click(QPointF(300, 250));                        // paint one dab, so exiting keeps the stick

        view->SetDrawTool(MyView::DT_SEL_LASSO);
        drag({ QPointF(250, 200), QPointF(330, 210), QPointF(360, 300), QPointF(300, 330), QPointF(240, 280) });
        QCoreApplication::processEvents();
        QVERIFY2(view->draw_mode, "the lasso drag left draw mode");
        QVERIFY2(!view->draw_selection.isEmpty(), "the lasso selected nothing");
        QVERIFY2(view->draw_selection.rectCount() > 1, "the lasso selected a plain rectangle");

        view->ExitDrawMode();
        QCoreApplication::processEvents();
        StickData *cs = view->my_animation->CurrentFrame()->CurrentStick();
        QVERIFY(cs != nullptr);
        QCOMPARE(cs->stick_type, (int)StickData::FREEHAND);
        view->EnterDrawMode(cs, true);                   // a draw tool click on a freehand
        QCoreApplication::processEvents();
        QVERIFY2(view->draw_mode, "Edit drawing left draw mode");
        view->SetDrawTool(MyView::DT_SEL_RECT);
        drag({ QPointF(250, 200), QPointF(300, 250), QPointF(350, 300) });
        QCoreApplication::processEvents();
        QVERIFY2(view->draw_mode, "the rectangle drag left draw mode");
        QVERIFY2(!view->draw_selection.isEmpty(), "the rectangle selected nothing");

        // polygon selection: clicks add vertices; a click on the first vertex closes it, Enter closes
        // it too, Esc drops it and leaves the selection as it was
        view->SetDrawTool(MyView::DT_SEL_POLY);
        for (const QPointF &p : { QPointF(250, 200), QPointF(340, 210), QPointF(300, 320), QPointF(250, 200) })
            click(p);
        QVERIFY2(view->draw_mode, "the polygon clicks left draw mode");
        QVERIFY2(view->draw_selection.rectCount() > 1, "the closed polygon selected no triangle");
        const QRegion triangle = view->draw_selection;
        click(QPointF(200, 150));
        click(QPointF(260, 150));
        QTest::keyClick(view, Qt::Key_Escape);
        QVERIFY2(view->draw_mode, "Esc on an open polygon left draw mode");
        QCOMPARE(view->draw_selection, triangle);
        for (const QPointF &p : { QPointF(260, 210), QPointF(330, 220), QPointF(290, 300) })
            click(p);
        QTest::keyClick(view, Qt::Key_Return);
        QVERIFY2(view->draw_mode, "Enter on an open polygon left draw mode");
        QVERIFY2(view->draw_selection != triangle && !view->draw_selection.isEmpty(), "Enter did not close the polygon");

        // another toolbar tool leaves draw mode with the freehand still selected; a click on a
        // panel tool must then work at once. widget.cpp, draw panel tool_group idClicked, verbatim
        auto tool_clicked = [this](int id) {
            if(!view->draw_mode && view->my_animation->current_frame != nullptr
                    && view->my_animation->CurrentFrame()->CurrentStickFigure() != nullptr){
                StickData *cs = view->my_animation->CurrentFrame()->CurrentStick();
                if(cs != nullptr && cs->stick_type == StickData::FREEHAND)
                    view->EnterDrawMode(cs, true);
            }
            view->SetDrawTool(id);
        };
        view->SetTool(NOTOOL);
        QCoreApplication::processEvents();
        QVERIFY(!view->draw_mode);
        tool_clicked(MyView::DT_SEL_LASSO);
        QVERIFY2(view->draw_mode, "a panel tool click did not enter draw mode");
        QCOMPARE(view->draw_tool, (int)MyView::DT_SEL_LASSO);
        drag({ QPointF(250, 200), QPointF(330, 210), QPointF(360, 300), QPointF(300, 330), QPointF(240, 280) });
        QCoreApplication::processEvents();
        QVERIFY2(view->draw_selection.rectCount() > 1, "the lasso after re-entering selected no lasso shape");
        view->SetTool(NOTOOL);
    }

    // The selection tools only select: a drag inside an existing selection makes a new one instead
    // of moving pixels. Moving them is the transform tool's job, and leaving it bakes the move with
    // the selection following the pixels. Select inverse pixels takes the rest of the canvas.
    void PixelSelectionToolsSelectAndTheTransformToolMoves()
    {
        AddFrame();
        view->resize(800, 600);
        StickData *stick = DrawStick(QPointF(100, 100), QPointF(200, 100));
        view->EnterDrawMode(stick, false);
        auto drag = [this](QPointF from, QPointF to) {
            QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(from));
            QTest::mouseMove(view->viewport(), view->mapFromScene((from + to) / 2));
            QTest::mouseMove(view->viewport(), view->mapFromScene(to));
            QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(to));
        };
        view->SetDrawTool(MyView::DT_SEL_RECT);
        drag(QPointF(220, 180), QPointF(380, 280));
        const QRegion first = view->draw_selection;
        QVERIFY2(!first.isEmpty(), "the rectangle selected nothing");
        drag(QPointF(260, 205), QPointF(340, 255));      // inside the first selection
        QVERIFY2(!view->draw_float_active, "a selection tool lifted the pixels");
        const QRegion second = view->draw_selection;
        QVERIFY2(!second.isEmpty() && second != first, "a drag inside the selection did not select anew");

        view->SetDrawTool(MyView::DT_TRANSFORM);
        drag(QPointF(300, 230), QPointF(340, 230));      // from the box centre, clear of the handles
        QVERIFY2(view->draw_float_active, "the transform tool did not lift the pixels");

        view->SetDrawTool(MyView::DT_SEL_RECT);
        QVERIFY2(!view->draw_float_active, "leaving the transform tool did not bake the pixels");
        // canvas pixels need not run along the scene axes (the canvas turns with its stick), so
        // check the distance moved, not the direction
        const QRect was = second.boundingRect(), now = view->draw_selection.boundingRect();
        QVERIFY2(QLineF(was.center(), now.center()).length() > 20 && qAbs(now.width() - was.width()) <= 2
                 && qAbs(now.height() - was.height()) <= 2,
                 qPrintable(QStringLiteral("selection at (%1,%2 %3x%4), was (%5,%6 %7x%8)")
                            .arg(now.left()).arg(now.top()).arg(now.width()).arg(now.height())
                            .arg(was.left()).arg(was.top()).arg(was.width()).arg(was.height())));

        const QRegion moved = view->draw_selection;
        view->InvertPixelSelection();
        QVERIFY(!view->draw_selection.intersects(moved));
        QCOMPARE(view->draw_selection.united(moved).boundingRect(), view->draw_canvas->rect());
        view->ExitDrawMode();
        view->SetTool(NOTOOL);
    }

    // The transform tool with nothing selected: a click anywhere selects the layer's painted
    // pixels and drags them; on an empty layer it does nothing.
    void TransformToolWithoutSelectionMovesTheWholeLayer()
    {
        AddFrame();
        view->resize(800, 600);
        StickData *stick = DrawStick(QPointF(100, 100), QPointF(200, 100));
        view->EnterDrawMode(stick, false);
        QImage &canvas = *view->draw_canvas;
        canvas.fill(Qt::transparent);
        view->DiscardPixelSelection();
        view->SetDrawTool(MyView::DT_TRANSFORM);
        const QPointF centre = view->mapToScene(view->viewport()->rect()).boundingRect().center();
        QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(centre));
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(centre));
        QVERIFY2(view->draw_selection.isEmpty() && !view->draw_float_active, "an empty layer got selected");

        const QRect painted(canvas.width()/2 - 20, canvas.height()/2 - 10, 40, 20);
        { QPainter p(&canvas); p.fillRect(painted, Qt::red); }
        const QPointF far = centre + QPointF(200, 150);  // well outside the painted pixels
        QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(far));
        QCOMPARE(view->draw_selection, QRegion(painted));
        QTest::mouseMove(view->viewport(), view->mapFromScene(far + QPointF(20, 0)));
        QTest::mouseMove(view->viewport(), view->mapFromScene(far + QPointF(40, 0)));
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(far + QPointF(40, 0)));
        QVERIFY2(view->draw_float_active, "the click did not lift the layer");
        QVERIFY2(view->draw_sel_t.manhattanLength() > 20, "the drag did not move the layer");
        view->ExitDrawMode();
        view->SetTool(NOTOOL);
    }

    // The paint bucket fills the closed area under the click with the Style fill colour and stops
    // at the stroke around it; with a pixel selection it fills the selection instead. Smooth
    // selection rounds the selection's corners and drops a speck narrower than the width.
    void BucketFillsClosedAreasAndSelectionsAndSmoothSelectionRounds()
    {
        AddFrame();
        view->resize(800, 600);
        StickData *stick = DrawStick(QPointF(100, 100), QPointF(200, 100));
        view->EnterDrawMode(stick, false);
        struct Restore { MyView *v; QBrush brush; ~Restore(){ v->my_brush = brush; } } restore{view, view->my_brush};
        QImage &canvas = *view->draw_canvas;
        const QPoint c(canvas.width()/2, canvas.height()/2);
        { QPainter p(&canvas); p.setPen(QPen(Qt::black, 3)); p.drawRect(QRect(c - QPoint(40, 40), QSize(80, 80))); }
        // the canvas centre sits on the viewport centre (EnterDrawMode())
        const QPointF centre = view->mapToScene(view->viewport()->rect()).boundingRect().center();
        view->SetDrawTool(MyView::DT_FILL);

        view->my_brush = QBrush(Qt::red);
        view->BucketFill(centre);
        QCOMPARE(canvas.pixelColor(c), QColor(Qt::red));
        QCOMPARE(canvas.pixelColor(c + QPoint(30, 0)), QColor(Qt::red));
        QCOMPARE(qAlpha(canvas.pixel(c + QPoint(60, 0))), 0); // outside the stroke: untouched

        const QRect square(c - QPoint(10, 10), QSize(20, 20));
        const QPoint speck = c + QPoint(100, 0);
        view->draw_selection = QRegion(square).united(QRect(speck, QSize(2, 2)));
        view->SmoothPixelSelection(4);
        QVERIFY(view->draw_selection.contains(c));
        QVERIFY2(!view->draw_selection.contains(square.topLeft()), "the corner was not rounded off");
        QVERIFY2(!view->draw_selection.contains(speck), "the speck survived the smoothing");

        // grow/shrink by a round reach: a 20 px square grown by 5 reaches 5 px out along the
        // axes but not the full diagonal; shrunk back by 5 it lies inside the original square
        const QRegion smoothed = view->draw_selection;
        view->draw_selection = QRegion(square);
        view->GrowPixelSelection(5);
        QVERIFY(view->draw_selection.contains(square.topLeft() + QPoint(10, -5)));
        QVERIFY(!view->draw_selection.contains(square.topLeft() + QPoint(10, -6)));
        QVERIFY2(!view->draw_selection.contains(square.topLeft() - QPoint(5, 5)), "the corner grew square");
        view->GrowPixelSelection(-5);
        QCOMPARE(view->draw_selection.boundingRect(), square);
        view->GrowPixelSelection(-3);
        QCOMPARE(view->draw_selection.boundingRect(), square.adjusted(3, 3, -3, -3));
        view->draw_selection = smoothed;

        view->my_brush = QBrush(Qt::blue);
        view->BucketFill(centre);
        QCOMPARE(canvas.pixelColor(c), QColor(Qt::blue));
        QCOMPARE(canvas.pixelColor(c + QPoint(30, 0)), QColor(Qt::red)); // outside the selection
        view->ExitDrawMode();
        view->SetTool(NOTOOL);
    }

    // Pattern mode: with a texture as the Style fill, the brush dab and the bucket are stencils and
    // every pixel they paint comes from the pattern as it lies in the scene (the brush transform
    // maps the tile to scene units), not from one colour. A red/blue checker tile, 4 scene units
    // per cell, on a canvas rotated with its stick: each painted pixel well inside a cell must have
    // that cell's colour.
    void BrushAndBucketPaintThePatternInPatternMode()
    {
        AddFrame();
        view->resize(800, 600);
        StickData *stick = DrawStick(QPointF(100, 100), QPointF(200, 100)); // canvas turned -90 deg
        view->EnterDrawMode(stick, false);
        struct Restore {
            MyView *v; QBrush brush; int size; bool pressure;
            ~Restore(){ v->my_brush = brush; v->draw_brush_size = size; v->draw_pressure_size = pressure; }
        } restore{view, view->my_brush, view->draw_brush_size, view->draw_pressure_size};
        QImage tile(2, 2, QImage::Format_ARGB32);
        tile.setPixel(0, 0, qRgb(255, 0, 0)); tile.setPixel(1, 1, qRgb(255, 0, 0));
        tile.setPixel(1, 0, qRgb(0, 0, 255)); tile.setPixel(0, 1, qRgb(0, 0, 255));
        QBrush pattern(tile);
        pattern.setTransform(QTransform::fromScale(4, 4));
        view->my_brush = pattern;
        view->draw_brush_size = 40;
        view->draw_pressure_size = false;
        QImage &canvas = *view->draw_canvas;
        const QPoint c(canvas.width()/2, canvas.height()/2);
        const QTransform scene_to_tile = pattern.transform().inverted();
        // painted pixels (alpha 255) inside @p area: how many match their cell, and how many don't
        auto score = [&](const QRect &area, int *red, int *blue){
            int good = 0, bad = 0;
            *red = *blue = 0;
            for(int y = area.top(); y <= area.bottom(); y++)
                for(int x = area.left(); x <= area.right(); x++){
                    const QColor got = canvas.pixelColor(x, y);
                    if(got.alpha() != 255)
                        continue;
                    const QPointF u = scene_to_tile.map(view->CanvasToScene(QPointF(x + 0.5, y + 0.5)));
                    const double fx = u.x() - std::floor(u.x()), fy = u.y() - std::floor(u.y());
                    if(fx < 0.2 || fx > 0.8 || fy < 0.2 || fy > 0.8)
                        continue; // near a cell edge: rounding may pick either side
                    const bool want_red = ((int(std::floor(u.x())) + int(std::floor(u.y()))) & 1) == 0;
                    const bool is_red = got.red() > got.blue();
                    (is_red == want_red ? good : bad)++;
                    (is_red ? *red : *blue)++;
                }
            return qMakePair(good, bad);
        };
        auto at = [this](QPoint px){ return view->mapFromScene(view->CanvasToScene(QPointF(px))); };

        canvas.fill(Qt::transparent);
        view->SetDrawTool(MyView::DT_BRUSH);
        QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(c));
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(c));
        int red = 0, blue = 0;
        auto result = score(QRect(c - QPoint(20, 20), QSize(40, 40)), &red, &blue);
        QVERIFY2(red > 20 && blue > 20, "the dab did not paint both colours of the pattern");
        QVERIFY2(result.second == 0, qPrintable(QString("%1 dab pixels off the pattern").arg(result.second)));
        QCOMPARE(qAlpha(canvas.pixel(c + QPoint(60, 0))), 0); // outside the dab

        canvas.fill(Qt::transparent);
        { QPainter p(&canvas); p.setPen(QPen(Qt::black, 3)); p.drawRect(QRect(c - QPoint(40, 40), QSize(80, 80))); }
        view->SetDrawTool(MyView::DT_FILL);
        view->BucketFill(view->CanvasToScene(QPointF(c)));
        result = score(QRect(c - QPoint(35, 35), QSize(70, 70)), &red, &blue);
        QVERIFY2(red > 100 && blue > 100, "the bucket did not fill with the pattern");
        QVERIFY2(result.second == 0, qPrintable(QString("%1 filled pixels off the pattern").arg(result.second)));
        view->ExitDrawMode();
        view->SetTool(NOTOOL);
    }

    // Ctrl+drag with a brush tool changes the brush size (right bigger, left smaller, 1..500) and
    // paints nothing; the silhouette shows during the drag only, inside OverlayBounds().
    void CtrlDragInDrawModeResizesTheBrush()
    {
        AddFrame();
        view->resize(800, 600);
        StickData *stick = DrawStick(QPointF(100, 100), QPointF(200, 100));
        view->EnterDrawMode(stick, false);
        struct Restore {
            MyView *v; int size; QTransform xf;
            ~Restore(){ v->ExitDrawMode(); v->SetTool(NOTOOL); v->setTransform(xf); v->draw_brush_size = size; }
        } restore{view, view->draw_brush_size, view->transform()};
        QWidget *port = view->viewport();
        const QPoint c = port->rect().center();
        auto move = [&](int dx, Qt::KeyboardModifiers mods){
            QMouseEvent e(QEvent::MouseMove, QPointF(c + QPoint(dx, 0)), port->mapToGlobal(QPointF(c + QPoint(dx, 0))),
                          Qt::NoButton, Qt::LeftButton, mods);
            QApplication::sendEvent(port, &e);
        };
        view->setTransform(QTransform());
        view->draw_brush_size = 40;
        view->draw_canvas->fill(Qt::transparent);
        QSignalSpy resized(view, &MyView::BrushAdjusted);
        for(int tool : { int(MyView::DT_BRUSH), int(MyView::DT_ERASER), int(MyView::DT_MAGNET) }){
            view->SetDrawTool(tool);
            view->draw_brush_size = 40;
            const QImage idle = port->grab().toImage();
            QTest::mousePress(port, Qt::LeftButton, Qt::ControlModifier, c);
            move(30, Qt::ControlModifier);
            QCOMPARE(view->draw_brush_size, 70);
            const QImage shown = port->grab().toImage();
            const QRect bounds = view->mapFromScene(view->OverlayBounds()).boundingRect().adjusted(-2, -2, 2, 2);
            int changed = 0, outside = 0;
            for(int y = 0; y < shown.height(); y++)
                for(int x = 0; x < shown.width(); x++)
                    if(shown.pixel(x, y) != idle.pixel(x, y)){
                        changed++;
                        outside += !bounds.contains(x, y);
                    }
            QVERIFY2(changed > 500, "no silhouette during the drag");
            for(int dx = -25; dx <= 25; dx++) // the outline is the tip's edge only, its inside stays clear
                QVERIFY2(qGray(shown.pixel(c + QPoint(dx, 0))) > 60, "outline drawn inside the tip");
            QCOMPARE(outside, 0);
            move(-15, Qt::NoModifier); // Ctrl let go first: still the same gesture
            QCOMPARE(view->draw_brush_size, 25);
            move(-300, Qt::ControlModifier);
            QCOMPARE(view->draw_brush_size, 1);
            move(5000, Qt::ControlModifier);
            QCOMPARE(view->draw_brush_size, 500);
            QTest::mouseRelease(port, Qt::LeftButton, Qt::ControlModifier, c);
            QCOMPARE(port->grab().toImage(), idle); // the silhouette is gone
        }
        QCOMPARE(resized.count(), 12);
        QCOMPARE(OpaqueBounds(*view->draw_canvas), QRect()); // nothing painted
        // zoomed in, a drag counts in scene units
        view->SetDrawTool(MyView::DT_BRUSH);
        view->draw_brush_size = 40;
        view->setTransform(QTransform::fromScale(2, 2));
        QTest::mousePress(port, Qt::LeftButton, Qt::ControlModifier, c);
        move(30, Qt::ControlModifier);
        QTest::mouseRelease(port, Qt::LeftButton, Qt::ControlModifier, c);
        QCOMPARE(view->draw_brush_size, 55);
        // without Ctrl the same press paints
        QTest::mouseClick(port, Qt::LeftButton, Qt::NoModifier, c);
        QVERIFY(!OpaqueBounds(*view->draw_canvas).isEmpty());
    }

    // Alt+drag with a brush tool changes the brush opacity (1% per screen pixel, 0..100) and paints
    // nothing; the silhouette's tint fades with it.
    void AltDragInDrawModeChangesTheBrushOpacity()
    {
        AddFrame();
        view->resize(800, 600);
        StickData *stick = DrawStick(QPointF(100, 100), QPointF(200, 100));
        view->EnterDrawMode(stick, false);
        struct Restore {
            MyView *v; int size, opacity; bool pressure; QTransform xf;
            ~Restore(){ v->ExitDrawMode(); v->SetTool(NOTOOL); v->setTransform(xf); v->draw_brush_size = size;
                        v->draw_brush_opacity = opacity; v->draw_pressure_opacity = pressure; }
        } restore{view, view->draw_brush_size, view->draw_brush_opacity, view->draw_pressure_opacity, view->transform()};
        QWidget *port = view->viewport();
        const QPoint c = port->rect().center();
        auto move = [&](int dx){
            QMouseEvent e(QEvent::MouseMove, QPointF(c + QPoint(dx, 0)), port->mapToGlobal(QPointF(c + QPoint(dx, 0))),
                          Qt::NoButton, Qt::LeftButton, Qt::AltModifier);
            QApplication::sendEvent(port, &e);
            return qRed(port->grab().toImage().pixel(c)); // the tint is blue: the red fades as it gets opaque
        };
        view->setTransform(QTransform::fromScale(2, 2)); // the zoom does not change the step
        view->draw_brush_size = 40;
        view->draw_brush_opacity = 50;
        view->draw_pressure_opacity = false;
        view->draw_canvas->fill(Qt::transparent);
        const QImage idle = port->grab().toImage();
        QTest::mousePress(port, Qt::LeftButton, Qt::AltModifier, c);
        const int more = move(30);
        QCOMPARE(view->draw_brush_opacity, 80);
        const int less = move(-30);
        QCOMPARE(view->draw_brush_opacity, 20);
        QVERIFY2(less > more + 50, qPrintable(QString("tint red %1 at 80%, %2 at 20%").arg(more).arg(less)));
        move(-300);
        QCOMPARE(view->draw_brush_opacity, 0);
        move(300);
        QCOMPARE(view->draw_brush_opacity, 100);
        QTest::mouseRelease(port, Qt::LeftButton, Qt::AltModifier, c);
        QCOMPARE(view->draw_brush_size, 40);
        QCOMPARE(port->grab().toImage(), idle);
        QCOMPARE(OpaqueBounds(*view->draw_canvas), QRect());
    }

    // Colorize: a tile pixel's darkness becomes the tint and its lightness stays white, alpha kept,
    // so a black-on-transparent screentone becomes a coloured one.
    void ColorizeTileTintsDarkPixelsAndKeepsAlpha()
    {
        QImage tile(4, 1, QImage::Format_ARGB32);
        tile.setPixel(0, 0, qRgba(0, 0, 0, 255));
        tile.setPixel(1, 0, qRgba(255, 255, 255, 255));
        tile.setPixel(2, 0, qRgba(0, 0, 0, 0));
        tile.setPixel(3, 0, qRgba(128, 128, 128, 255));
        const QImage out = ColorizeTile(tile, QColor(200, 40, 0));
        QCOMPARE(out.pixel(0, 0), qRgba(200, 40, 0, 255));
        QCOMPARE(out.pixel(1, 0), qRgba(255, 255, 255, 255));
        QCOMPARE(qAlpha(out.pixel(2, 0)), 0);
        QCOMPARE(out.pixel(3, 0), qRgba(227, 147, 128, 255)); // halfway to white
    }

    // The magic wand selects the connected area within the tolerance of the clicked colour: a
    // touching near-red joins at tolerance 32 but not at 0, a separate red area never does, a
    // touching blue never does. Shift adds, Alt subtracts. Smoothness rounds the picked area,
    // and an area the smoothing would erase entirely (a thin line) stays selected as picked.
    void MagicWandSelectsConnectedSimilarColourAndSmooths()
    {
        AddFrame();
        view->resize(800, 600);
        StickData *stick = DrawStick(QPointF(100, 100), QPointF(200, 100));
        view->EnterDrawMode(stick, false);
        struct Restore { MyView *v; int tolerance, smooth; ~Restore(){ v->draw_wand_tolerance = tolerance; v->draw_wand_smooth = smooth; } }
            restore{view, view->draw_wand_tolerance, view->draw_wand_smooth};
        QImage &canvas = *view->draw_canvas;
        canvas.fill(Qt::transparent);
        view->DiscardPixelSelection();
        const QPoint c(canvas.width()/2, canvas.height()/2);
        const QRect a(c + QPoint(-60, -20), QSize(40, 40));
        const QRect near_red(c + QPoint(-20, -20), QSize(20, 40));   // touches a's right edge
        const QRect b(c + QPoint(40, -20), QSize(30, 30));        // apart from a
        const QRect blue(c + QPoint(-60, 20), QSize(40, 20));     // touches a's bottom edge
        const QRect line(c + QPoint(-60, 70), QSize(80, 2));
        {
            QPainter p(&canvas);
            p.fillRect(a, Qt::red);
            p.fillRect(near_red, QColor(230, 20, 20));
            p.fillRect(b, Qt::red);
            p.fillRect(blue, Qt::blue);
            p.fillRect(line, Qt::green);
        }
        auto at = [this](const QRect &r){ return view->CanvasToScene(QPointF(r.center())); };
        auto same = [](const QRegion &x, const QRegion &y){ return x.xored(y).isEmpty(); };
        view->SetDrawTool(MyView::DT_WAND);
        view->draw_wand_smooth = 0;

        view->draw_wand_tolerance = 32;
        view->MagicWandSelect(at(a), Qt::NoModifier);
        QVERIFY2(same(view->draw_selection, QRegion(a).united(near_red)), "tolerance 32 did not pick a plus the near-red");
        view->draw_wand_tolerance = 0;
        view->MagicWandSelect(at(a), Qt::NoModifier);
        QVERIFY2(same(view->draw_selection, QRegion(a)), "tolerance 0 picked more than the exact colour");
        view->MagicWandSelect(at(b), Qt::ShiftModifier);
        QVERIFY2(same(view->draw_selection, QRegion(a).united(b)), "Shift did not add");
        view->MagicWandSelect(at(a), Qt::AltModifier);
        QVERIFY2(same(view->draw_selection, QRegion(b)), "Alt did not subtract");

        view->draw_wand_smooth = 4;
        view->MagicWandSelect(at(a), Qt::NoModifier);
        QVERIFY(view->draw_selection.contains(a.center()));
        QVERIFY2(!view->draw_selection.contains(a.topLeft()), "the corner was not rounded off");
        view->draw_wand_smooth = 8;
        view->MagicWandSelect(at(line), Qt::NoModifier);
        QVERIFY2(same(view->draw_selection, QRegion(line)), "the smoothing erased the thin line's selection");
        view->ExitDrawMode();
        view->SetTool(NOTOOL);
    }

    // Smudge, blur, burn, dodge and magnet rework the painted pixels under the brush, one draw-local undo
    // step per stroke, and choosing one drops the pixel selection like the brush. Real mouse events
    // on a midtone square: the smudge drags paint out past its edge, the blur softens the edge both
    // ways, burn/dodge apply an exposure curve that darkens/lightens the tones once per stroke without
    // painting black/white or touching alpha (repeated passes build up), and the magnet drags the edge
    // along with the cursor and, held still, changes nothing (it used to keep pinching toward the
    // press until the paint collapsed into a point).
    void SmudgeBlurAndMagnetReworkPaintedPixels()
    {
        AddFrame();
        view->resize(800, 600);
        StickData *stick = DrawStick(QPointF(100, 100), QPointF(200, 100));
        view->EnterDrawMode(stick, false);
        struct Restore {
            MyView *v; int size, force, blur, burn, dodge, magnet, burn_range, dodge_range, sponge_flow, sponge_mode; bool pressure;
            ~Restore(){ v->draw_brush_size = size; v->draw_smudge_force = force; v->draw_blur_strength = blur;
                        v->draw_burn_strength = burn; v->draw_dodge_strength = dodge;
                        v->draw_magnet_strength = magnet; v->draw_burn_range = burn_range;
                        v->draw_dodge_range = dodge_range; v->draw_sponge_flow = sponge_flow;
                        v->draw_sponge_mode = sponge_mode; v->draw_pressure_size = pressure; }
        } restore{view, view->draw_brush_size, view->draw_smudge_force, view->draw_blur_strength,
                  view->draw_burn_strength, view->draw_dodge_strength, view->draw_magnet_strength,
                  view->draw_burn_range, view->draw_dodge_range, view->draw_sponge_flow,
                  view->draw_sponge_mode, view->draw_pressure_size};
        view->draw_brush_size = 30;
        view->draw_pressure_size = false; // the dab is the dialled size
        QImage &canvas = *view->draw_canvas;
        const QPoint c(canvas.width()/2, canvas.height()/2);
        const QRect square(c - QPoint(20, 20), QSize(40, 40));
        const QColor base(160, 128, 96);
        auto reset = [&]{
            canvas.fill(Qt::transparent);
            QPainter(&canvas).fillRect(square, base);
        };
        auto at = [this](QPoint px){ return view->mapFromScene(view->CanvasToScene(QPointF(px))); };
        auto alpha = [&](QPoint px){ return qAlpha(canvas.pixel(px)); };
        auto stroke = [&](QPoint from, QPoint to){
            QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(from));
            for(int i = 1; i <= 8; i++)
                QTest::mouseMove(view->viewport(), at(from + (to - from) * i / 8));
            QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(to));
        };

        // a stroke tool drops the pixel selection, as the brush does
        view->SetDrawTool(MyView::DT_SEL_RECT);
        view->draw_selection = QRegion(square);
        view->SetDrawTool(MyView::DT_SMUDGE);
        QVERIFY(view->draw_selection.isEmpty());

        reset();
        view->draw_smudge_force = 100;
        const QPoint right = c + QPoint(40, 0), left = c - QPoint(40, 0); // transparent, either side
        QCOMPARE(alpha(right), 0);
        stroke(c + QPoint(10, 0), c + QPoint(50, 0));
        QVERIFY2(alpha(right) > 0, "the smudge did not drag the red out");
        stroke(c - QPoint(10, 0), c - QPoint(50, 0));
        QVERIFY(alpha(left) > 0);
        view->DrawStrokeUndo();
        QCOMPARE(alpha(left), 0);   // one undo takes the whole second stroke back...
        QVERIFY(alpha(right) > 0);  // ...and only it
        view->draw_smudge_force = 0;
        reset();
        stroke(c + QPoint(10, 0), c + QPoint(50, 0));
        QCOMPARE(alpha(right), 0); // force 0 carries nothing
        // in between, the carried paint thins out: the brush holds the result of its last dab, not
        // the paint of the press (which laid the same trail however long the stroke)
        view->draw_smudge_force = 50;
        reset();
        stroke(c + QPoint(10, 0), c + QPoint(150, 0));
        QVERIFY(alpha(right) > 0);
        QVERIFY2(alpha(c + QPoint(80, 0)) < alpha(right) && alpha(c + QPoint(140, 0)) < 32,
                 "the smudge trail did not fade");

        view->SetDrawTool(MyView::DT_BLUR);
        view->draw_blur_strength = 100;
        reset();
        const QPoint edge_in = QPoint(square.right(), c.y()), edge_out = edge_in + QPoint(2, 0);
        stroke(edge_in, edge_in);
        QVERIFY2(alpha(edge_in) < 255 && alpha(edge_out) > 0, "the blur did not soften the edge");
        QVERIFY(alpha(c) == 255); // out of the brush

        view->SetDrawTool(MyView::DT_BURN);
        view->draw_burn_strength = 100;
        view->draw_burn_range = MyView::TONE_MIDTONES;
        reset();
        stroke(c, c);
        const QRgb burned = canvas.pixel(c);
        QVERIFY2(qRed(burned) > 0 && qRed(burned) < qRed(base.rgb()),
                 "burn 100 painted flat black instead of darkening the midtones");
        QVERIFY(qGreen(burned) < qGreen(base.rgb()) && qBlue(burned) < qBlue(base.rgb()));
        QVERIFY(qRed(burned) > qGreen(burned) && qGreen(burned) > qBlue(burned)); // keeps the colour ordering
        QCOMPARE(alpha(c), 255);   // ...without changing the painted coverage
        QCOMPARE(alpha(right), 0); // transparent pixels stay transparent
        // overlapping dabs in one stroke do not compound (constant application per stroke)
        reset();
        stroke(c - QPoint(15, 0), c + QPoint(15, 0));
        QCOMPARE(canvas.pixel(c), burned);
        // separate strokes build up
        reset();
        stroke(c, c);
        stroke(c, c);
        QVERIFY2(qRed(canvas.pixel(c)) < qRed(burned), "a second burn pass did not darken further");
        view->draw_burn_strength = 0;
        reset();
        stroke(c, c);
        QCOMPARE(canvas.pixel(c), base.rgb()); // burn 0 leaves the colour alone

        view->SetDrawTool(MyView::DT_DODGE);
        view->draw_dodge_strength = 100;
        view->draw_dodge_range = MyView::TONE_MIDTONES;
        reset();
        QCOMPARE(qRed(canvas.pixel(c)), qRed(base.rgb()));
        stroke(c, c);
        const QRgb dodged = canvas.pixel(c);
        QVERIFY2(qRed(dodged) > qRed(base.rgb()) && qRed(dodged) < 255,
                 "dodge 100 painted flat white instead of lightening the midtones");
        QVERIFY(qGreen(dodged) > qGreen(base.rgb()) && qBlue(dodged) > qBlue(base.rgb()));
        QVERIFY(qRed(dodged) > qGreen(dodged) && qGreen(dodged) > qBlue(dodged));
        QCOMPARE(alpha(c), 255);   // ...without changing the painted coverage
        QCOMPARE(alpha(right), 0); // transparent pixels stay transparent
        reset();
        stroke(c - QPoint(15, 0), c + QPoint(15, 0));
        QCOMPARE(canvas.pixel(c), dodged); // one stroke applies the exposure once
        reset();
        stroke(c, c);
        stroke(c, c);
        QVERIFY2(qRed(canvas.pixel(c)) > qRed(dodged), "a second dodge pass did not lighten further");
        view->draw_dodge_strength = 0;
        reset();
        stroke(c, c);
        QCOMPARE(canvas.pixel(c), base.rgb()); // dodge 0 leaves the colour alone

        // the range picks which tones move: Shadows dodge lifts pure black; Midtones leaves it alone
        view->draw_dodge_strength = 100;
        view->draw_dodge_range = MyView::TONE_SHADOWS;
        canvas.fill(Qt::transparent);
        QPainter(&canvas).fillRect(square, Qt::black);
        stroke(c, c);
        QVERIFY2(qRed(canvas.pixel(c)) > 0 && qRed(canvas.pixel(c)) < 255,
                 "shadows dodge did not lift black");
        QCOMPARE(alpha(c), 255);
        view->draw_dodge_range = MyView::TONE_MIDTONES;
        canvas.fill(Qt::transparent);
        QPainter(&canvas).fillRect(square, Qt::black);
        stroke(c, c);
        QCOMPARE(qRed(canvas.pixel(c)), 0); // midtones preserves both endpoints

        // a semi-transparent pixel keeps its alpha while its colour is dodged
        canvas.fill(Qt::transparent);
        QPainter(&canvas).fillRect(square, QColor(base.red(), base.green(), base.blue(), 128));
        stroke(c, c);
        QCOMPARE(alpha(c), 128);
        const QColor translucent = canvas.pixelColor(c);
        QVERIFY(translucent.red() > base.red() && translucent.blue() > base.blue());
        QVERIFY(translucent.blue() < 255);

        // sponge: Desaturate pulls HSL saturation to zero (grey of the same lightness), Saturate
        // raises it, both keep alpha; flow 0 changes nothing
        view->SetDrawTool(MyView::DT_SPONGE);
        view->draw_sponge_flow = 100;
        view->draw_sponge_mode = MyView::SPONGE_DESATURATE;
        reset();
        stroke(c, c);
        const QRgb desaturated = canvas.pixel(c);
        QVERIFY2(qRed(desaturated) == qGreen(desaturated) && qGreen(desaturated) == qBlue(desaturated),
                 "sponge Desaturate did not turn the midtone grey");
        QVERIFY(qRed(desaturated) > 0 && qRed(desaturated) < 255);
        QCOMPARE(alpha(c), 255);
        QCOMPARE(alpha(right), 0);
        view->draw_sponge_flow = 0;
        reset();
        stroke(c, c);
        QCOMPARE(canvas.pixel(c), base.rgb());
        view->draw_sponge_flow = 100;
        view->draw_sponge_mode = MyView::SPONGE_SATURATE;
        reset();
        stroke(c, c);
        const QRgb saturated = canvas.pixel(c);
        QVERIFY2(qRed(saturated) > qRed(base.rgb()) && qBlue(saturated) < qBlue(base.rgb()),
                 "sponge Saturate did not boost the saturation");
        QCOMPARE(alpha(c), 255);
        canvas.fill(Qt::transparent);
        QPainter(&canvas).fillRect(square, QColor(base.red(), base.green(), base.blue(), 128));
        stroke(c, c);
        QCOMPARE(alpha(c), 128);
        QVERIFY(canvas.pixelColor(c).red() > base.red());
        // a grey has no hue to boost (it used to turn red), and a barely tinted one stays barely tinted
        auto click = [&]{ // one dab (stroke(c, c) stamps one more at each of its moves)
            QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(c));
            QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(c));
        };
        view->draw_sponge_flow = 50;
        canvas.fill(QColor(128, 128, 128));
        click();
        QCOMPARE(canvas.pixel(c), qRgb(128, 128, 128));
        canvas.fill(QColor(129, 128, 128));
        click();
        QVERIFY2(qRed(canvas.pixel(c)) < 135, "Saturate blew a near-grey up");
        // a low flow adds up across strokes instead of being rounded away at each dab
        view->draw_sponge_mode = MyView::SPONGE_DESATURATE;
        view->draw_sponge_flow = 1;
        reset();
        for(int i = 0; i < 60; i++)
            click();
        QVERIFY2(qRed(canvas.pixel(c)) < 150 && qBlue(canvas.pixel(c)) > 106, "a flow of 1% never adds up");
        QVERIFY(qRed(canvas.pixel(c)) > 128); // ...and is not all the way either

        // Ctrl+Z with the button still down: the rest of a burn/dodge stroke works on the canvas the
        // undo left, it does not paint the undone stroke back from its press-time snapshot
        view->draw_burn_strength = view->draw_dodge_strength = 100; // at 0 the dabs do nothing
        for(int tone_tool : {int(MyView::DT_BURN), int(MyView::DT_DODGE)}){
            view->SetDrawTool(MyView::DT_BRUSH);
            canvas.fill(Qt::transparent);
            stroke(c + QPoint(0, 120), c + QPoint(0, 120)); // an undo step with nothing around c
            stroke(c - QPoint(60, 0), c + QPoint(60, 0));
            QVERIFY(alpha(right) > 0);
            view->SetDrawTool(tone_tool);
            QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(c));
            view->Undo();
            QCOMPARE(alpha(right), 0);
            for(int x = 5; x <= 60; x += 5)
                QTest::mouseMove(view->viewport(), at(c + QPoint(x, 0)));
            QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(c + QPoint(60, 0)));
            QVERIFY2(alpha(right) == 0, "the tone stroke painted undone pixels back");
        }

        view->SetDrawTool(MyView::DT_MAGNET);
        view->draw_brush_size = 60; // a reach of 30 px: a 12 px drag does not fold the warp
        view->draw_magnet_strength = 100;
        const QPoint pulled = edge_in + QPoint(10, 0);
        reset();
        QCOMPARE(alpha(pulled), 0);
        stroke(edge_in, edge_in + QPoint(12, 0));
        QVERIFY2(alpha(pulled) > 250, "the magnet did not drag the edge along");
        QCOMPARE(alpha(c - QPoint(19, 0)), 255); // 38 px from the press: out of reach
        reset();
        const QImage before = canvas.copy();
        stroke(edge_in, edge_in); // held still
        QVERIFY2(canvas == before, "a magnet held still moved pixels");
        view->ExitDrawMode();
        view->SetTool(NOTOOL);
    }

    // The built-in tip's two shape knobs, which every draw-panel preset (pencils, aerograph,
    // ink pen) is just a parameter set over: hardness is the fully opaque core radius,
    // roundness squashes the tip vertically inside a mask that stays square (so StampBrush()'s
    // per-dab scaling stays uniform). Hardness 100 in particular used to come out as the
    // SOFTEST tip: its gradient stop landed on 1.0 and QGradient::setColorAt() replaces a stop
    // at an existing position, so it overwrote the transparent rim.
    void RoundBrushHardnessAndRoundnessShapeTheTip()
    {
        QImage hard = MyView::MakeRoundBrush(64, 100, 100);
        QImage soft = MyView::MakeRoundBrush(64, 0, 100);
        QCOMPARE(qAlpha(hard.pixel(32, 32)), 255);  // both solid in the middle (the soft one's
        QVERIFY(qAlpha(soft.pixel(32, 32)) > 240);  // centre pixel samples half a pixel off it)
        QCOMPARE(qAlpha(hard.pixel(32, 5)), 255);   // near the rim: still solid at 100% hardness
        QVERIFY(qAlpha(soft.pixel(32, 5)) < 64);    // feathered from the centre out at 0%

        QImage flat = MyView::MakeRoundBrush(64, 100, 50);
        QCOMPARE(flat.size(), hard.size());         // square mask: uniform dab scaling still holds
        QCOMPARE(qAlpha(flat.pixel(32, 5)), 0);     // squashed to half height: top rim is empty
        QCOMPARE(qAlpha(flat.pixel(5, 32)), 255);   // ...while the width is untouched
    }

    // The "Brush" BORDER: the outline is stamped with a brush tip instead of traced by the pen,
    // through the same BrushStroke/StampAlongPath() pair draw mode stamps with. Rendered, because
    // the whole claim is about what reaches the canvas, and in three parts:
    //   1) the pen must NOT also draw its own outline (it did, until StrokeWithBrush() returned
    //      true and FillAndStroke() honoured it), which shows up as a widely spaced brush border
    //      covering far less than the continuous line;
    //   2) spacing must actually act on a border, exactly as it acts on a freehand stroke;
    //   3) the whole thing must survive a save/load — it is the one style entry that is not a
    //      QBrush, so unlike every other fill/stroke kind it needed real serialization (record
    //      version 6) rather than riding along inside QPen/QBrush's own operators.
    void BrushBorderStampsTheOutlineInsteadOfTracingIt()
    {
        StickData rect;
        rect.stick_type = StickData::RECT;
        rect.my_line = QLineF(100, 50, 100, 150);
        rect.img_angle = 0;
        rect.img_w_scale = 60;
        rect.brush = QBrush(Qt::NoBrush);          // solo il bordo: ogni pixel dipinto è suo
        rect.pen = QPen(Qt::blue, 8);
        rect.stroke_brush.stamp = MyView::MakeRoundBrush(32, 100, 100); // punta piena, bordo netto

        auto painted_pixels = [](StickData *data, bool onion = false){
            QGraphicsScene render_scene;
            render_scene.setSceneRect(0, 0, 200, 220);
            StickGraphicsItem *render_view = new StickGraphicsItem(data); // owned by the scene
            render_view->onion_render = onion; // as MyView::RenderOnionSkin() sets it
            render_scene.addItem(render_view);
            QImage img(200, 220, QImage::Format_ARGB32);
            img.fill(Qt::white);
            QPainter painter(&img);
            render_scene.render(&painter, QRectF(0, 0, 200, 220), QRectF(0, 0, 200, 220));
            painter.end();
            int painted = 0;
            for(int y = 0; y < img.height(); y++)
                for(int x = 0; x < img.width(); x++)
                    if(img.pixelColor(x, y) != QColor(Qt::white))
                        painted++;
            return painted;
        };

        rect.stroke_brush.spacing = 25;
        const int dense = painted_pixels(&rect);
        rect.stroke_brush.spacing = 600;
        const int sparse = painted_pixels(&rect);
        QImage no_brush_stamp;
        qSwap(rect.stroke_brush.stamp, no_brush_stamp);
        const int plain_pen = painted_pixels(&rect);
        qSwap(rect.stroke_brush.stamp, no_brush_stamp);

        QVERIFY2(sparse > 0, "the brush border painted nothing at all");
        QVERIFY2(sparse * 2 < dense, qPrintable(QStringLiteral("border spacing ignored: %1 px at "
                                     "600%% vs %2 px at 25%%").arg(sparse).arg(dense)));
        // la penna non traccia ANCHE il suo contorno: a dab radi si copre molto meno della linea
        // continua, mentre disegnandoli entrambi il conto sarebbe almeno quello della penna
        QVERIFY2(sparse * 2 < plain_pen, qPrintable(QStringLiteral("the pen drew the outline as "
                                     "well: %1 px stamped vs %2 px with the pen alone")
                                     .arg(sparse).arg(plain_pen)));

        // ...e vale per OGNI tipo con un percorso, non solo per il rettangolo, con un
        // riempimento sotto (il caso reale): conta i soli pixel del colore della penna, così un
        // contorno tracciato si distingue dal riempimento che gli sta dietro
        const struct { const char *name; int type; } types[] = {
            { "LINE", StickData::LINE }, { "RECT", StickData::RECT },
            { "CIRCLE", StickData::CIRCLE }, { "TRAPEZOID", StickData::TRAPEZOID },
            { "TAPER", StickData::TAPER }, { "POLYGON", StickData::POLYGON },
            { "MULTILINE", StickData::MULTILINE } };
        auto pen_coloured_pixels = [](StickData *data){
            QGraphicsScene render_scene;
            render_scene.setSceneRect(0, 0, 240, 240);
            render_scene.addItem(new StickGraphicsItem(data));
            QImage img(240, 240, QImage::Format_ARGB32);
            img.fill(Qt::white);
            QPainter painter(&img);
            render_scene.render(&painter, QRectF(0, 0, 240, 240), QRectF(0, 0, 240, 240));
            painter.end();
            int n = 0;
            for(int y = 0; y < img.height(); y++)
                for(int x = 0; x < img.width(); x++)
                    if(img.pixelColor(x, y) == QColor(Qt::blue)) n++;
            return n;
        };
        for(const auto &t : types){
            StickData d;
            d.stick_type = t.type;
            d.my_line = QLineF(100, 60, 100, 160);
            d.img_angle = 0;
            d.img_w_scale = 60;
            d.img_h_scale = 60;
            d.brush = QBrush(Qt::red);                 // riempimento pieno sotto il bordo
            d.pen = QPen(Qt::blue, 8);
            if(t.type == StickData::POLYGON || t.type == StickData::MULTILINE){
                d.polygon_points = { QPointF(0.4, 0.3), QPointF(-0.4, 0.6) };
                d.vertex_curvatures = { 0, 0, 0, 0 };
                d.vertex_widths = { 8, 8, 8, 8 };
            }
            const int traced = pen_coloured_pixels(&d);
            d.stroke_brush.stamp = MyView::MakeRoundBrush(32, 100, 100);
            d.stroke_brush.spacing = 600;
            const int stamped = pen_coloured_pixels(&d);
            QVERIFY2(stamped > 0 && stamped * 2 < traced,
                     qPrintable(QStringLiteral("%1: pen outline still drawn under the dabs "
                                "(%2 px stamped vs %3 px traced)")
                                .arg(t.name).arg(stamped).arg(traced)));
        }

        // the ONION SKIN goes through here like everything else, in flat grey. Leaving it to the
        // pen (which is what excluding onion_render did) put a solid outline on every ghost frame
        // of a stick that is stamped on the canvas: a solid border visible BEHIND the brush.
        // The flag is per view (the render view's), so nothing has to be reset afterwards.
        StickData ghost;
        ghost.stick_type = StickData::RECT;
        ghost.my_line = QLineF(100, 50, 100, 150);
        ghost.img_angle = 0;
        ghost.img_w_scale = 60;
        ghost.brush = QBrush(Qt::NoBrush);
        ghost.pen = QPen(Qt::blue, 8);
        const int ghost_traced = painted_pixels(&ghost, true);
        ghost.stroke_brush.stamp = MyView::MakeRoundBrush(32, 100, 100);
        ghost.stroke_brush.spacing = 600;
        const int ghost_stamped = painted_pixels(&ghost, true);
        QVERIFY2(ghost_stamped > 0, "the onion skin of a brush border painted nothing");
        QVERIFY2(ghost_stamped * 2 < ghost_traced,
                 qPrintable(QStringLiteral("the onion skin traced a solid outline under the "
                            "dabs: %1 px stamped vs %2 px traced")
                            .arg(ghost_stamped).arg(ghost_traced)));

        // e il giro attraverso lo stream: version 6, nessun campo perso
        rect.stroke_brush.spacing = 40;
        rect.stroke_brush.angle = -30;
        rect.stroke_brush.size_jitter = 15;
        rect.stroke_brush.angle_jitter = 70;
        rect.stroke_brush.opacity_jitter = 55;
        QByteArray blob;
        QDataStream out(&blob, QIODevice::WriteOnly);
        out << rect;
        StickData back;
        QDataStream in(&blob, QIODevice::ReadOnly);
        in >> back;
        QCOMPARE(back.stroke_brush.stamp.size(), rect.stroke_brush.stamp.size());
        QCOMPARE(back.stroke_brush.spacing, 40);
        QCOMPARE(back.stroke_brush.angle, -30);
        QCOMPARE(back.stroke_brush.size_jitter, 15);
        QCOMPARE(back.stroke_brush.angle_jitter, 70);
        QCOMPARE(back.stroke_brush.opacity_jitter, 55);

        // colore, diametro e opacità NON sono memorizzati: StrokeBrush() li rilegge dalla penna,
        // così i controlli di colore/spessore/opacità che già esistono comandano anche qui
        back.pen = QPen(QColor(0, 128, 0, 128), 17);
        const BrushStroke assembled = back.StrokeBrush();
        QCOMPARE(assembled.color, QColor(0, 128, 0, 128));
        QCOMPARE(assembled.size, 17.0);
        QVERIFY(qAbs(assembled.opacity - 128/255.0) < 0.01);

        // un TEXT ha un contorno ma non un percorso da percorrere: la voce non gli si applica
        back.stick_type = StickData::TEXT;
        QVERIFY(back.PaintsStroke());
        QVERIFY(!back.StrokesAPath());
    }

    // A stick-anchored paint's placement is stored in the STICK's frame — a texture's offset is a
    // translation the local frame then rotates, an ObjectMode gradient's is a displacement inside a
    // box ObjectGradientTurn() turns — while the arrow handle speaks scene coordinates. Reading one
    // as the other moved the paint along the stick's angle instead of along the drag: for a stick
    // pointing UP (img_angle 180) exactly backwards, which is the report this pins. Rendered rather
    // than asserted on the stored numbers, because the claim is about what lands on the canvas.
    // Also pins that a type which never hands its brush to the painter shows no fill arrow at all.
    void TextureArrowDragMovesThePaintTheWayItWasDragged()
    {
        AddFrame();
        view->resize(800, 600);
        DrawStick(QPointF(300, 400), QPointF(300, 300));   // verso l'ALTO: il frame è girato di 180
        StickData *stick = CurrentStickFigure()->stick_list.last();
        stick->stick_type = StickData::RECT;
        // il tipo cambia dopo il disegno, e img_angle lo riallineano alla spina i percorsi che lo
        // usano (StickFigure::Elongate() e simili): qui va messo a mano, come negli altri slot
        stick->img_angle = 180;                            // convenzione -atan2(dx,dy) per il verso su
        stick->img_w_scale = 120;                          // forma larga: i due sensori ci stanno dentro
        stick->pen = QPen(Qt::NoPen);                      // solo il riempimento, nessun contorno
        // una macchia radiale: dove sta il bianco si legge in un pixel, senza ambiguità di direzione
        QRadialGradient spot(QPointF(0.5, 0.5), 0.5);
        spot.setCoordinateMode(QGradient::ObjectMode);
        spot.setStops({ QGradientStop(0.0, Qt::white), QGradientStop(1.0, Qt::black) });
        stick->brush = QBrush(spot);
        CurrentStickFigure()->current_stick = stick;
        view->SetTool(NOTOOL);
        view->show_fill_texture_arrow = true;
        // senza questo il test non misurerebbe nulla: è il frame ruotato a rendere il caso interessante
        QVERIFY2(qAbs(qAbs(stick->img_angle) - 180.0) < 0.5, "lo stick non punta in su: niente da misurare");

        // luminanza in un punto di scena, dipinta da una COPIA dei soli campi che servono:
        // avvolgere lo stick VIVO in una seconda StickGraphicsItem gli ruberebbe il back-pointer
        auto bright_at = [](const StickData *from, const QPoint &probe){
            StickData copy;
            copy.stick_type = from->stick_type;
            copy.my_line = from->my_line;
            copy.img_angle = from->img_angle;
            copy.img_w_scale = from->img_w_scale;
            copy.brush = from->brush;
            copy.brush_follows_stick = from->brush_follows_stick;
            copy.pen = QPen(Qt::NoPen);
            QGraphicsScene render_scene;
            render_scene.setSceneRect(0, 0, 600, 600);
            render_scene.addItem(new StickGraphicsItem(&copy)); // la scena possiede la view
            QImage img(600, 600, QImage::Format_ARGB32);
            img.fill(Qt::red);
            QPainter painter(&img);
            render_scene.render(&painter, QRectF(0, 0, 600, 600), QRectF(0, 0, 600, 600));
            painter.end();
            return qGray(img.pixelColor(probe).rgb());
        };
        // simmetrici rispetto al centro della forma (300,350), dentro i suoi 240..360 x 300..400
        const QPoint left(265, 350), right(335, 350);
        QVERIFY(qAbs(bright_at(stick, left) - bright_at(stick, right)) < 12); // macchia centrata

        QPointF tail, tip;
        QVERIFY(view->TextureArrowPoints(true, &tail, &tip));
        QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                          view->mapFromScene(tail));
        QTest::mouseMove(view->viewport(), view->mapFromScene(tail + QPointF(40, 0)));
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                            view->mapFromScene(tail + QPointF(40, 0)));
        stick = CurrentStickFigure()->stick_list.last();
        // la presa ha funzionato (altrimenti il confronto sotto passerebbe a macchia ferma)
        QVERIFY(ReadGradientXf(stick->brush).offset != QPointF(0, 0));
        // ...e la macchia è andata a DESTRA, come il trascinamento
        QVERIFY2(bright_at(stick, right) > bright_at(stick, left) + 20,
                 "il riempimento non ha seguito la freccia");
        // la freccia ridisegnata sta dove il mouse l'ha lasciata: Read e Write sono inversi
        QPointF moved_tail, moved_tip;
        QVERIFY(view->TextureArrowPoints(true, &moved_tail, &moved_tip));
        QVERIFY(QLineF(moved_tail, tail + QPointF(40, 0)).length() < 1.0);

        // un tipo che non passa il brush al painter non ha un riempimento da puntare: niente
        // freccia, per quanta geometria il pennello contenga (StickData::PaintsFill())
        for(qint32 no_fill : { qint32(StickData::LINE), qint32(StickData::MULTILINE),
                              qint32(StickData::TEXT), qint32(StickData::IMAGE),
                              qint32(StickData::FREEHAND) }){
            stick->stick_type = no_fill;
            QVERIFY2(!view->TextureArrowPoints(true, &tail, &tip),
                     qPrintable(QStringLiteral("tipo %1: freccia di riempimento mostrata")
                                    .arg(no_fill)));
        }
        stick->stick_type = StickData::RECT;               // ...e per un tipo che riempie sì
        QVERIFY(view->TextureArrowPoints(true, &tail, &tip));
    }

    // Widget::ChooseStyle() calls ChooseCurrent() when "Pattern" is picked as the paint type. The
    // window re-opens with the last tile still highlighted: without the signal the fill kept the
    // gradient it had, while the library showed a pattern as chosen.
    void PatternLibraryChoosesTheShownTileAgain()
    {
        QTemporaryDir dir;
        PatternLibrary empty(dir.path());
        QSignalSpy none(&empty, &PatternLibrary::patternChosen);
        empty.ChooseCurrent();
        QCOMPARE(none.count(), 0);          // no tiles: nothing to adopt

        QImage tile(8, 8, QImage::Format_ARGB32);
        tile.fill(Qt::red);
        QVERIFY(tile.save(dir.filePath("tile_1.png")));
        tile.fill(Qt::blue);
        QVERIFY(tile.save(dir.filePath("tile_2.png")));
        PatternLibrary library(dir.path());
        QSignalSpy chosen(&library, &PatternLibrary::patternChosen);
        QListWidget *grid = library.findChild<QListWidget*>();
        QVERIFY(grid);
        QCOMPARE(grid->count(), 2);

        library.ChooseCurrent();            // nothing clicked yet: the first tile
        QCOMPARE(chosen.count(), 1);
        QCOMPARE(chosen.last().at(0).value<QImage>().pixelColor(0, 0), QColor(Qt::red));
        QVERIFY(grid->item(0)->isSelected());

        grid->setCurrentRow(1);
        library.ChooseCurrent();            // re-opened: the tile still highlighted
        QCOMPARE(chosen.count(), 2);
        QCOMPARE(chosen.last().at(0).value<QImage>().pixelColor(0, 0), QColor(Qt::blue));
    }

    // A gradient's transparency lives in its stops (see
    // GradientOpacityLivesInTheStopsAndTheSliderIsEnabled for why it can live nowhere else), so
    // per-stop alpha is the only way to dial a gradient that FADES rather than one uniformly
    // faded. The box has to write the selected stop only, and it has to be echoed back on a
    // selection change — a stale echo would slam the newly selected stop to the previous one's
    // alpha at the first nudge, which is the failure mode UpdateStyleControls() exists for.
    // One dialog class serves fill and border, linear and radial, so this covers all four.
    void GradientStopAlphaIsEditablePerStop()
    {
        for(GradientDialog::Kind kind : { GradientDialog::LINEAR, GradientDialog::RADIAL }){
            GradientDialog dialog(kind);
            QSpinBox *alpha = dialog.findChild<QSpinBox*>("gradient_stop_alpha");
            QVERIFY(alpha);
            QCOMPARE(alpha->value(), 100);          // lo stop 0 di partenza è opaco, e l'eco lo dice

            alpha->setValue(40);
            QGradientStops stops = dialog.Gradient().stops();
            QCOMPARE(stops.size(), 2);
            QVERIFY(qAbs(stops[0].second.alphaF() - 0.4) < 0.01);
            QCOMPARE(stops[1].second.alpha(), 255); // solo lo stop selezionato cambia
            QCOMPARE(stops[0].second.rgb(), QColor(Qt::white).rgb()); // e ne cambia solo l'alpha

            // l'eco: selezionare l'altro stop deve portare il SUO alpha nella casella
            QListWidget *list = dialog.findChild<QListWidget*>();
            QVERIFY(list);
            list->setCurrentRow(1);
            QCOMPARE(alpha->value(), 100);
            list->setCurrentRow(0);
            QCOMPARE(alpha->value(), 40);
        }
    }

    // A picture, a texture fill/stroke and a border-brush tip are all read back by
    // StickData::operator>> as freshly decoded, INDEPENDENT pixel buffers, so a figure that
    // exists through N frames used to cost N copies of each of its images (measured: 60
    // frames of one 11 MB picture = ~690 MB). The load-time pool gives every record that
    // reads identical pixels the same buffer instead. QImage is copy-on-write, so this is
    // invisible: sharing is only ever an allocation, never a semantic change — which the
    // detach check at the bottom is here to prove.
    void LoadedImagesShareOneBufferAcrossRecords()
    {
        ClearStickImagePool(); // stato definito: altri slot hanno già caricato immagini

        QImage tile(16, 16, QImage::Format_ARGB32);
        tile.fill(Qt::magenta);
        QImage tip(12, 12, QImage::Format_Alpha8);
        for(int y = 0; y < 12; y++)
            memset(tip.scanLine(y), y * 20, tip.bytesPerLine());

        StickData source;
        source.stick_type = StickData::IMAGE;
        source.my_line = QLineF(0, 0, 0, 40);
        QImage *picture = new QImage(24, 24, QImage::Format_ARGB32);
        picture->fill(Qt::darkCyan);
        source.stick_img_list << picture;
        source.img_name_list << "shared";
        source.stick_img = picture;
        QBrush fill(tile);
        fill.setTransform(QTransform::fromScale(0.5, 0.5).rotate(30)); // il piazzamento deve sopravvivere
        source.brush = fill;
        QPen stroke(QBrush(tile), 4);
        source.pen = stroke;
        source.stroke_brush.stamp = tip;

        QByteArray bytes;
        {
            QDataStream out(&bytes, QIODevice::WriteOnly);
            out << source;
        }
        // DUE record letti dallo stesso blocco: è la situazione di uno stesso stick presente
        // in due frame diversi, che è il caso che moltiplicava la memoria
        StickData first, second;
        {
            QDataStream in(&bytes, QIODevice::ReadOnly);
            in >> first;
        }
        {
            QDataStream in(&bytes, QIODevice::ReadOnly);
            in >> second;
        }

        QCOMPARE(*first.stick_img, *picture);              // i pixel sono ancora quelli giusti
        QVERIFY(first.stick_img != second.stick_img);      // oggetti QImage distinti, come prima
        QCOMPARE(first.stick_img->constBits(), second.stick_img->constBits()); // ...ma un solo buffer
        QCOMPARE(first.brush.textureImage().constBits(),
                 second.brush.textureImage().constBits());
        QCOMPARE(first.pen.brush().textureImage().constBits(),
                 second.pen.brush().textureImage().constBits());
        QCOMPARE(first.stroke_brush.stamp.constBits(), second.stroke_brush.stamp.constBits());
        // la texture della penna e quella del riempimento sono gli stessi pixel: una sola copia
        QCOMPARE(first.brush.textureImage().constBits(),
                 first.pen.brush().textureImage().constBits());
        // il piazzamento della texture (scala/angolo/offset) non deve essere toccato dallo scambio
        QCOMPARE(first.brush.transform(), fill.transform());
        QCOMPARE(first.pen.widthF(), stroke.widthF());

        // copy-on-write: scrivere su una copia condivisa non tocca l'altra
        first.stick_img->fill(Qt::yellow);
        QCOMPARE(second.stick_img->pixelColor(0, 0), QColor(Qt::darkCyan));
        QVERIFY(first.stick_img->constBits() != second.stick_img->constBits());

        ClearStickImagePool();
    }

    // The file half of the same problem: every record used to inline its own copy of its
    // pixels, so one picture in N frames was encoded N times (measured: a realistic 60-frame
    // animation at 218 MB, of which 1.9 MB was content). v3 writes an ImageTable once, ahead
    // of the frames, and the records index into it. Checked by SIZE — the only way to tell
    // "written once" from "written N times and read back correctly".
    void AnimationFileWritesEachDistinctImageOnce()
    {
        ClearStickImagePool();

        // un'immagine non comprimibile, così il suo peso nel file si vede. Tenuta PER VALORE:
        // le copie che finiscono negli stick sono di proprietà loro, e LoadAnimation() più
        // sotto le distrugge tutte prima che il confronto finale avvenga.
        QImage expected(200, 200, QImage::Format_ARGB32);
        quint32 noise = 12345; // LCG: rumore riproducibile, e PNG non riesce a comprimerlo
        for(int y = 0; y < 200; y++){
            QRgb *row = reinterpret_cast<QRgb*>(expected.scanLine(y));
            for(int x = 0; x < 200; x++){
                noise = noise * 1664525u + 1013904223u;
                row[x] = qRgba((noise >> 16) & 255, (noise >> 8) & 255, noise & 255, 255);
            }
        }
        qint64 one_image_bytes = 0;
        {
            QByteArray encoded;
            QDataStream out(&encoded, QIODevice::WriteOnly);
            out << expected;
            one_image_bytes = encoded.size();
        }
        QVERIFY(one_image_bytes > 20000); // se comprimesse, la misura sotto non direbbe nulla

        const QString path = QDir::temp().filePath("sam_imagetable_test.sam");
        qint64 size_with_one = 0, size_with_five = 0;
        for(int frame = 0; frame < 5; frame++){
            AddFrame();
            DrawStick(QPointF(120, 120), QPointF(120, 200));
            StickData *stick = CurrentStickFigure()->stick_list.last();
            stick->stick_type = StickData::IMAGE;
            stick->stick_img_list << new QImage(expected); // stessi pixel in ogni frame
            stick->img_name_list << "noise";
            stick->stick_img = stick->stick_img_list.last();
            view->my_animation->SaveAnimation(path);
            if(frame == 0) size_with_one = QFileInfo(path).size();
            if(frame == 4) size_with_five = QFileInfo(path).size();
        }

        // la misura: quattro frame in più con la STESSA immagine devono costare meno di una
        // sola copia in più di quell'immagine. Senza tabella ne costerebbero quattro.
        const qint64 growth = size_with_five - size_with_one;
        QVERIFY2(growth < one_image_bytes,
                 qPrintable(QStringLiteral("4 frame con la stessa immagine hanno aggiunto %1 byte, "
                                           "contro %2 per una sola copia: è stata riscritta ogni volta")
                                .arg(growth).arg(one_image_bytes)));

        // e il contenuto torna indietro intatto
        view->ClearUndo();
        view->my_animation->LoadAnimation(path);
        ClearStickImagePool();
        view->MoveToFrame(view->my_animation->frame_list[0]);
        int checked = 0;
        for(Frame *f : view->my_animation->frame_list){
            for(StickFigure *figure : f->stick_figures){
                for(StickData *s : figure->stick_list){
                    if(s->stick_type != StickData::IMAGE)
                        continue;
                    QVERIFY(s->stick_img != nullptr);
                    QCOMPARE(*s->stick_img, expected);
                    checked++;
                }
            }
        }
        QCOMPARE(checked, 5);

        QFile::remove(path);
        // gli slot successivi assumono che AddFrame() accodi in fondo (vedi la nota in
        // GenerateInbetweensInterpolatesAndIsOneUndoStep)
        view->MoveToFrame(view->my_animation->frame_list.last());
    }

    // A brush tip is a MASK: only its alpha means anything (AbrBrush::stamp's contract, and
    // TintedStamp() drops the RGB through CompositionMode_SourceIn anyway). Holding one as
    // ARGB32 therefore costs four bytes per pixel to say what one byte says — 163 MB against
    // 40 MB for a real 20-tip smoke pack. The saving is only legitimate if every consumer
    // renders identically from either format, which is what this checks.
    void BrushTipsAreAlpha8AndRenderIdentically()
    {
        const QImage tip = MyView::MakeRoundBrush(64, 70, 100);
        QCOMPARE(tip.format(), QImage::Format_Alpha8);

        BrushStroke as_alpha8;
        as_alpha8.stamp = tip;
        as_alpha8.color = QColor(200, 40, 40);
        as_alpha8.size = 24;
        BrushStroke as_argb32 = as_alpha8;
        as_argb32.stamp = tip.convertToFormat(QImage::Format_ARGB32);

        const QImage dab8 = BrushDab(as_alpha8);
        const QImage dab32 = BrushDab(as_argb32);
        QCOMPARE(dab8.size(), dab32.size());
        QCOMPARE(dab8.convertToFormat(QImage::Format_ARGB32),
                 dab32.convertToFormat(QImage::Format_ARGB32));

        // e lungo un contorno, che è la strada del bordo a pennello
        QPainterPath path;
        path.addRect(10, 10, 60, 40);
        QImage stamped8(90, 70, QImage::Format_ARGB32), stamped32(90, 70, QImage::Format_ARGB32);
        stamped8.fill(Qt::transparent);
        stamped32.fill(Qt::transparent);
        { QPainter p(&stamped8);  StampAlongPath(&p, path, as_alpha8); }
        { QPainter p(&stamped32); StampAlongPath(&p, path, as_argb32); }
        QCOMPARE(stamped8, stamped32);

        // il round trip su file riporta ARGB32 (QDataStream scrive PNG), e operator>> lo
        // riconverte: senza quella riconversione il risparmio sparirebbe al primo caricamento
        StickData source;
        source.stick_type = StickData::RECT;
        source.my_line = QLineF(0, 0, 0, 30);
        source.stroke_brush.stamp = tip;
        QByteArray bytes;
        {
            QDataStream out(&bytes, QIODevice::WriteOnly);
            out << source;
        }
        StickData loaded;
        {
            QDataStream in(&bytes, QIODevice::ReadOnly);
            in >> loaded;
        }
        QCOMPARE(loaded.stroke_brush.stamp.format(), QImage::Format_Alpha8);
        QCOMPARE(loaded.stroke_brush.stamp, tip);
        ClearStickImagePool();
    }

    // "Save brush" stores the selected tip PLUS the host's live parameters in a .mbrush
    // collection — the parameters are the whole reason the format exists, since an .abr carries
    // only a shape. What the grid shows afterwards has been through the file (Populate() reloads
    // it), so reading it back off the item is what pins the codec; deleting the last tip must
    // take the collection with it, or the combo keeps an empty entry forever.
    void UserBrushCollectionRoundTripsAndDeletes()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        BrushPicker picker(dir.path());
        QAbstractButton *save = picker.findChild<QAbstractButton*>("drawBrushSaveBtn");
        QAbstractButton *remove = picker.findChild<QAbstractButton*>("drawBrushDeleteBtn");
        QVERIFY(save && remove);
        QVERIFY(!save->isEnabled() && !remove->isEnabled()); // no parameters yet, built-in collection

        BrushPreset dialled;
        dialled.size = 33;
        dialled.spacing = 77;
        dialled.hardness = 41;
        dialled.angle = -40;
        dialled.size_jitter = 19;
        dialled.opacity_jitter = 12;
        picker.SetParamsProvider([dialled]{ return dialled; });

        BrushPreset seen;
        QObject::connect(&picker, &BrushPicker::presetChosen, &picker,
                         [&seen](const BrushPreset &p){ seen = p; });
        QVERIFY(save->isEnabled());
        picker.SaveBrush(QStringLiteral("Test tip"));
        QVERIFY(remove->isEnabled()); // the user's own collection is showing

        const QString file = dir.path() + "/My brushes.mbrush";
        QVERIFY(QFile::exists(file));
        QCOMPARE(seen.name, QStringLiteral("Test tip"));
        QCOMPARE(seen.spacing, 77);
        QCOMPARE(seen.hardness, 41);
        QCOMPARE(seen.angle, -40);
        QCOMPARE(seen.size_jitter, 19);
        QCOMPARE(seen.opacity_jitter, 12);
        // lo stamp torna Alpha8 come ci era andato (QDataStream lo riporta ARGB32)
        QCOMPARE(picker.CurrentStamp().format(), QImage::Format_Alpha8);
        QCOMPARE(picker.CurrentStamp().size(), QSize(128, 128));

        picker.DeleteBrush(false);
        QVERIFY(!QFile::exists(file));
    }

    // Import di un .bundle di Krita (kritabundle.cpp): uno ZIP di preset .kpp (un PNG con l'XML
    // nel chunk di testo "preset") e delle punte che nominano. Costruito qui byte per byte, così
    // ogni mappatura è inchiodata a un valore che può venire solo dal file: il grigio di un .gbr
    // È la copertura, una punta PNG dipinge dove è scura, spaziatura/angolo/scala/opacità x flow
    // passano, e i motori e le gomme senza equivalente sono contati come saltati, non indovinati.
    // La lettura passa dal .mbrush scritto, cioè dalla griglia del picker che lo ricarica.
    void KritaBundleImportConvertsPresetsAndTips()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        // GIMP brush v2, 6x4, grigio 200 ovunque tranne il primo pixel
        QByteArray gbr;
        {
            QDataStream s(&gbr, QIODevice::WriteOnly);
            s.setByteOrder(QDataStream::BigEndian);
            s << quint32(28 + 4) << quint32(2) << quint32(6) << quint32(4) << quint32(1);
            s.writeRawData("GIMP", 4);
            s << quint32(10);
            s.writeRawData("tip", 4);
            for(int i = 0; i < 6 * 4; i++)
                s << quint8(i == 0 ? 0 : 200);
        }
        // GIMP pattern 2x1 RGB: rosso, blu
        QByteArray pat;
        {
            QDataStream s(&pat, QIODevice::WriteOnly);
            s.setByteOrder(QDataStream::BigEndian);
            s << quint32(24 + 3) << quint32(1) << quint32(2) << quint32(1) << quint32(3);
            s.writeRawData("GPAT", 4);
            s.writeRawData("p1", 3);
            s << quint8(255) << quint8(0) << quint8(0) << quint8(0) << quint8(0) << quint8(255);
        }
        auto png = [](const QImage &image){
            QByteArray out;
            QBuffer buffer(&out);
            buffer.open(QIODevice::WriteOnly);
            image.save(&buffer, "PNG");
            return out;
        };
        QImage dot(10, 10, QImage::Format_RGB32);
        dot.fill(Qt::white);
        dot.setPixel(3, 3, qRgb(0, 0, 0));
        auto kpp = [&png](const QString &name, const QString &paintop, const QString &brush,
                          const QString &extra = QString()){
            QImage thumb(4, 4, QImage::Format_ARGB32);
            thumb.fill(Qt::white);
            thumb.setText("preset", QString("<Preset name=\"%1\" paintopid=\"%2\"><param type=\"string\" "
                                            "name=\"brush_definition\"><![CDATA[%3]]></param>%4</Preset>")
                                        .arg(name, paintop, brush, extra));
            return png(thumb);
        };
        auto param = [](const QString &name, const QString &value){
            return QString("<param type=\"internal\" name=\"%1\"><![CDATA[%2]]></param>").arg(name, value);
        };

        const QString bundle = dir.filePath("Test pack.bundle");
        {
            QZipWriter zip(bundle);
            zip.addFile("mimetype", "application/x-krita-resourcebundle");
            zip.addFile("brushes/tip.gbr", gbr);
            zip.addFile("brushes/dot.png", png(dot));
            zip.addFile("patterns/p1.pat", pat);
            zip.addFile("patterns/p2.png", png(dot));
            zip.addFile("paintoppresets/a.kpp", kpp("A gbr", "paintbrush",
                "<Brush type=\"gbr_brush\" filename=\"tip.gbr\" scale=\"5\" spacing=\"0.3\" angle=\"1.5708\"/>",
                param("OpacityValue", "0.5") + param("FlowValue", "0.5") + param("PressureRotation", "true")
                + param("RotationSensor", "<params id=\"fuzzy\"/>") + param("RotationValue", "0.4")));
            zip.addFile("paintoppresets/b.kpp", kpp("B png", "paintbrush",
                "<Brush type=\"png_brush\" filename=\"dot.png\" scale=\"1\" spacing=\"0.05\" angle=\"0\"/>"));
            zip.addFile("paintoppresets/c.kpp", kpp("C auto", "paintbrush",
                "<Brush type=\"auto_brush\" spacing=\"2\" angle=\"0\"><MaskGenerator type=\"circle\" "
                "diameter=\"40\" ratio=\"0.5\" hfade=\"0.3\"/></Brush>"));
            zip.addFile("paintoppresets/d.kpp", kpp("D smudge", "colorsmudge",
                "<Brush type=\"png_brush\" filename=\"dot.png\"/>"));
            zip.addFile("paintoppresets/e.kpp", kpp("E eraser", "paintbrush",
                "<Brush type=\"png_brush\" filename=\"dot.png\"/>", param("CompositeOp", "erase")));
            zip.addFile("paintoppresets/f.kpp", kpp("F Krita's own tip", "paintbrush",
                "<Brush type=\"png_brush\" filename=\"not_in_the_bundle.png\"/>"));
        }

        const QString collection = dir.filePath("Test pack.mbrush");
        int skipped = -1;
        QCOMPARE(ImportKritaBundle(bundle, collection, &skipped), 3);
        QCOMPARE(skipped, 3);
        QCOMPARE(ImportKritaBundle(dir.filePath("nope.bundle"), dir.filePath("nope.mbrush")), 0);
        QVERIFY(!QFile::exists(dir.filePath("nope.mbrush")));

        BrushPicker picker(dir.path());
        QComboBox *combo = picker.findChild<QComboBox*>();
        QListWidget *grid = picker.findChild<QListWidget*>();
        QVERIFY(combo && grid);
        QList<BrushPreset> seen;
        QObject::connect(&picker, &BrushPicker::presetChosen, &picker,
                         [&seen](const BrushPreset &p){ seen << p; });
        combo->setCurrentIndex(combo->findData(collection));   // Populate() seleziona la riga 0
        QCOMPARE(grid->count(), 3);
        grid->setCurrentRow(1);
        grid->setCurrentRow(2);
        QCOMPARE(seen.size(), 3);
        auto stamp = [grid](int row){ return grid->item(row)->data(Qt::UserRole).value<QImage>(); };

        QCOMPARE(seen[0].name, QStringLiteral("A gbr"));
        QCOMPARE(seen[0].size, 30);          // 6 px x scala 5
        QCOMPARE(seen[0].spacing, 30);
        QCOMPARE(seen[0].angle, 90);
        QCOMPARE(seen[0].opacity, 25);       // opacità 0.5 x flow 0.5
        QCOMPARE(seen[0].angle_jitter, 40);
        QCOMPARE(stamp(0).size(), QSize(6, 4));
        QCOMPARE(qAlpha(stamp(0).pixel(0, 0)), 0);
        QCOMPARE(qAlpha(stamp(0).pixel(1, 0)), 200);

        QCOMPARE(seen[1].name, QStringLiteral("B png"));
        QCOMPARE(seen[1].size, 10);
        QCOMPARE(seen[1].spacing, 5);
        QCOMPARE(seen[1].angle_jitter, 0);
        QCOMPARE(qAlpha(stamp(1).pixel(3, 3)), 255);  // il nero dipinge...
        QCOMPARE(qAlpha(stamp(1).pixel(0, 0)), 0);    // ...il bianco no

        QCOMPARE(seen[2].name, QStringLiteral("C auto"));
        QCOMPARE(seen[2].size, 40);
        QCOMPARE(seen[2].spacing, 200);
        QCOMPARE(seen[2].hardness, 30);
        QCOMPARE(seen[2].roundness, 50);
        QCOMPARE(stamp(2).size(), QSize(128, 128));

        const QList<PatPattern> patterns = LoadKritaBundlePatterns(bundle);
        QCOMPARE(patterns.size(), 2);
        QCOMPARE(patterns[0].name, QStringLiteral("p1"));
        QCOMPARE(patterns[0].tile.size(), QSize(2, 1));
        QCOMPARE(patterns[0].tile.pixel(0, 0), qRgb(255, 0, 0));
        QCOMPARE(patterns[0].tile.pixel(1, 0), qRgb(0, 0, 255));
        QCOMPARE(patterns[1].tile.size(), QSize(10, 10));
    }

    // mfvideo.cpp: the mp4 is encoded by Media Foundation (Windows' H.264 encoder), not ffmpeg.
    // Replicates what ImageExport::run() does in MFVIDEO mode, which in turn comes from
    // MyMainWindow::StartMediaFoundationRender().
    void MediaFoundationEncodesAnMp4FromAnImageSequence()
    {
#ifndef Q_OS_WIN
        QSKIP("Media Foundation is Windows-only (mfvideo.cpp is compiled only on win32)");
#else
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        // odd sides on purpose: H.264 rejects them and the writer must round them
        QStringList frames;
        for(int i = 0; i < 12; ++i){
            QImage img(321, 241, QImage::Format_ARGB32);
            img.fill(Qt::white);
            QPainter p(&img);
            p.setBrush(Qt::red);
            p.drawRect(10 * i, 100, 40, 40);
            p.end();
            const QString path = dir.filePath(QString("img_%1.png").arg(i));
            QVERIFY(img.save(path));
            frames << path;
        }

        const QString out = dir.filePath("out.mp4");
        QString error;
        QList<int> encoded; // the export's progress bar counts these
        QVERIFY2(WriteMp4WithMediaFoundation(out, frames, 24, &error, [&encoded](int n){ encoded << n; }),
                 qPrintable(error));
        QCOMPARE(encoded.count(), 12);
        QCOMPARE(encoded.last(), 12);

        QFile f(out);
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QByteArray written = f.readAll();
        f.close();
        QVERIFY(written.size() > 2000);        // an empty container weighs a few hundred bytes
        QVERIFY(written.contains("ftyp"));     // it really is an mp4...
        QVERIFY(written.contains("avc1"));     // ...with an H.264 track inside

        // a failure must stay a failure, not an empty file reported as good
        QVERIFY(!WriteMp4WithMediaFoundation(dir.filePath("none.mp4"), QStringList(), 24, &error));
        QVERIFY(!error.isEmpty());
#endif
    }

    // ImageExport gira in un thread mentre l'utente continua a modificare l'animazione: deve
    // renderizzare l'istantanea presa alla costruzione, non il modello vivo (che il thread della
    // UI può cambiare o liberare sotto di lui). E modo/percorso sono suoi: quando erano globali,
    // un'anteprima creata durante un export li sovrascriveva e l'export non scriveva nulla.
    // Infine l'anteprima si renderizza allo zoom della view, non alla risoluzione della tela.
    void ExportRendersTheSnapshotTakenAtConstruction()
    {
        struct Restore {
            MyView *v; QPen pen;
            ~Restore(){ v->my_pen = pen; v->setTransform(QTransform()); }
        } restore{view, view->my_pen};
        struct Reap { ImageExport *e; ~Reap(){ e->wait(); delete e; } };

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        AddFrame();
        view->my_pen = QPen(Qt::black, 20);
        StickData *stick = DrawStick(QPointF(100, 100), QPointF(100, 300));

        Reap exporter{new ImageExport(nullptr, dir.filePath("img.png"), FFMPEG)};
        view->setTransform(QTransform::fromScale(0.5, 0.5));
        Reap preview{new ImageExport(nullptr, "", PREVIEW)};
        // il modello cambia DOPO la costruzione, prima che i thread partano
        stick->my_line = QLineF(600, 100, 600, 300);

        QSignalSpy finished(exporter.e, &ImageExport::ImageExportFinished);
        QSignalSpy progress(exporter.e, &ImageExport::ExportProgress);
        exporter.e->start();
        preview.e->start();
        QVERIFY(exporter.e->wait(30000));
        QVERIFY(preview.e->wait(30000));

        QCOMPARE(finished.count(), 1);
        QCOMPARE(finished[0][0].toInt(), FFMPEG);
        QCOMPARE(exporter.e->rendered_files.count(), view->my_animation->frame_list.count());
        // rendering is the first half of the progress bar, encoding (ffmpeg's) the second
        const int frame_count = view->my_animation->frame_list.count();
        QCOMPARE(progress.count(), frame_count);
        QCOMPARE(progress.last(), (QVariantList{frame_count, 2 * frame_count}));
        const QImage frame(exporter.e->rendered_files.last());
        QCOMPARE(frame.size(), QSize(W, H));
        QVERIFY2(qGray(frame.pixel(100, 200)) < 64, "the export lost the stick where it was");
        QVERIFY2(qGray(frame.pixel(600, 200)) > 192, "the export rendered the live model");

        const qreal k = qMin(1.0, 0.5 * view->devicePixelRatioF());
        QCOMPARE(preview.e->preview_scale, k);
        QCOMPARE(preview.e->preview_frames.count(), view->my_animation->frame_list.count());
        const QImage shown = preview.e->preview_frames.last();
        QCOMPARE(shown.size(), QSize(qRound(W * k), qRound(H * k)));
        QVERIFY(qGray(shown.pixel(qRound(100 * k), qRound(200 * k))) < 64);
        QVERIFY(qGray(shown.pixel(qRound(600 * k), qRound(200 * k))) > 192);
    }

    /// @brief Reads the JPEG frames of an MJPEG .avi back through its idx1 index, checking the
    ///        RIFF sizes on the way; returns no frames if the file is malformed.
    static QList<QImage> ReadAviFrames(const QString &file, quint32 *total_frames)
    {
        QFile in(file);
        if(!in.open(QIODevice::ReadOnly))
            return {};
        const QByteArray avi = in.readAll();
        auto u32 = [&avi](qsizetype at){ return qFromLittleEndian<quint32>(avi.constData() + at); };
        if(!avi.startsWith("RIFF") || avi.mid(8, 4) != "AVI " || u32(4) != quint32(avi.size() - 8))
            return {};
        const qsizetype avih = avi.indexOf("avih");
        const qsizetype movi = avi.indexOf("movi");
        const qsizetype idx1 = avi.lastIndexOf("idx1");
        if(avih < 0 || movi < 0 || idx1 < 0 || avi.indexOf("MJPG") < 0)
            return {};
        *total_frames = u32(avih + 8 + 16);
        QList<QImage> frames;
        for(quint32 i = 0; i < u32(idx1 + 4) / 16; i++){
            const qsizetype entry = idx1 + 8 + i * 16;
            const qsizetype chunk = movi + u32(entry + 8);
            if(avi.mid(chunk, 4) != "00dc" || u32(chunk + 4) != u32(entry + 12))
                return {};
            frames.append(QImage::fromData(avi.mid(chunk + 8, u32(chunk + 4)), "JPG"));
        }
        return frames;
    }

    // avimjpeg.cpp: SAM writes the AVI itself (it replaced the image2Avi.exe helper). Sizes,
    // frame count and index must be patched in by Close(), and every chunk must be a JPEG of
    // the video's size; odd-sized JPEGs exercise the word-alignment padding.
    void AviWriterProducesPlayableMjpeg()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString file = dir.filePath("out.avi");
        MjpegAviWriter writer;
        QVERIFY2(writer.Open(file, QSize(33, 17), 12), qPrintable(writer.error));
        for(QColor colour : {QColor(Qt::red), QColor(Qt::green), QColor(Qt::blue)}){
            QImage frame(33, 17, QImage::Format_ARGB32_Premultiplied);
            frame.fill(colour);
            QVERIFY2(writer.AddFrame(frame, 90), qPrintable(writer.error));
        }
        QVERIFY(!writer.AddFrame(QImage(10, 10, QImage::Format_RGB32), 90)); // wrong size refused
        QVERIFY2(writer.Close(), qPrintable(writer.error));

        quint32 total = 0;
        const QList<QImage> frames = ReadAviFrames(file, &total);
        QCOMPARE(total, 3u);
        QCOMPARE(frames.count(), 3);
        for(const QImage &frame : frames)
            QCOMPARE(frame.size(), QSize(33, 17));
        QVERIFY(qRed(frames[0].pixel(16, 8)) > 200 && qBlue(frames[0].pixel(16, 8)) < 60);
        QVERIFY(qBlue(frames[2].pixel(16, 8)) > 200 && qRed(frames[2].pixel(16, 8)) < 60);
    }

    // ImageExport in AVI mode renders straight into the video: only the chosen frame range,
    // at the chosen scale, and no image files next to it.
    void AviExportRendersTheRangeAtTheChosenScale()
    {
        struct Restore {
            MyView *v; QPen pen;
            ~Restore(){ v->my_pen = pen; }
        } restore{view, view->my_pen};
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        AddFrame();
        view->my_pen = QPen(Qt::black, 20);
        DrawStick(QPointF(100, 100), QPointF(100, 300));
        const int last = view->my_animation->frame_list.count() - 1;
        const QString file = dir.filePath("range.avi");

        ImageExport *exporter = new ImageExport(nullptr, "", AVI, file, 24, 95, 0.5, last, last);
        QSignalSpy finished(exporter, &ImageExport::ImageExportFinished);
        exporter->start();
        QVERIFY(exporter->wait(30000));
        const QString error = exporter->video_error;
        delete exporter;
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(finished.count(), 1);
        QCOMPARE(QDir(dir.path()).entryList(QDir::Files), QStringList{"range.avi"});

        quint32 total = 0;
        const QList<QImage> frames = ReadAviFrames(file, &total);
        QCOMPARE(total, 1u);
        QCOMPARE(frames.count(), 1);
        QCOMPARE(frames[0].size(), QSize(qRound(W * 0.5), qRound(H * 0.5)));
        QVERIFY2(qGray(frames[0].pixel(50, 100)) < 64, "the stick is missing from the scaled frame");
        QVERIFY(qGray(frames[0].pixel(250, 100)) > 192);
    }

    // Un onion skin si renderizza solo sull'ingombro delle figure del suo frame, non su tutta la
    // scena (1.44x la tela per fantasma): il pixmap deve restare piccolo e, posizionato col suo
    // offset, cadere esattamente dove lo stick era — il pixel sotto lo stick è dipinto, quelli
    // accanto no.
    void OnionSkinIsCroppedToTheFiguresAndStaysInPlace()
    {
        struct Restore {
            MyView *v; QPen pen;
            ~Restore(){ onion_skin_sb->setValue(0); v->my_pen = pen; }
        } restore{view, view->my_pen};
        view->my_pen = QPen(Qt::black, 12); // spesso: il pixel campionato non dipende dall'arrotondamento
        AddFrame();
        DrawStick(QPointF(300, 150), QPointF(300, 250));
        AddFrame(); // il frame precedente diventa il fantasma
        onion_skin_sb->setValue(1);
        view->UpdateOnionSkins();

        QCOMPARE(view->onion_skins.count(), 1);
        QGraphicsPixmapItem *ghost = view->onion_skins.first();
        const QImage pixels = ghost->pixmap().toImage();
        QVERIFY2(pixels.width() < W / 2 && pixels.height() < H / 2, "the ghost was not cropped");
        auto alpha_at = [&](QPointF scene_point){
            QPoint p = (scene_point - ghost->offset()).toPoint();
            return pixels.rect().contains(p) ? qAlpha(pixels.pixel(p)) : 0;
        };
        QVERIFY2(alpha_at(QPointF(300, 200)) > 0, "the ghost is not where the stick was");
        QCOMPARE(alpha_at(QPointF(300, 200) + QPointF(40, 0)), 0);
    }

    // The onion ghost is cached on its Frame (Frame::onion_pixmap): showing the onion skins again
    // reuses it, and only leaving the frame (the only one an edit can reach) renders it again, so
    // the ghost follows an edit made while that frame was current.
    void OnionSkinGhostIsCachedUntilItsFrameIsLeft()
    {
        struct Restore { ~Restore(){ onion_skin_sb->setValue(0); } } restore;
        AddFrame();
        Frame *ghost_frame = view->my_animation->current_frame;
        DrawStick(QPointF(300, 150), QPointF(300, 250));
        AddFrame();
        onion_skin_sb->setValue(1);
        view->UpdateOnionSkins();
        QVERIFY(!ghost_frame->onion_dirty);
        QVERIFY(!ghost_frame->onion_pixmap.isNull());
        const qint64 first = ghost_frame->onion_pixmap.cacheKey();
        view->UpdateOnionSkins();
        QCOMPARE(ghost_frame->onion_pixmap.cacheKey(), first); // reused, not rendered again

        view->MoveToFrame(ghost_frame);
        DrawStick(QPointF(500, 150), QPointF(500, 250));
        view->MoveToFrame(view->my_animation->frame_list.last()); // back to the last frame
        QVERIFY2(ghost_frame->onion_pixmap.cacheKey() != first, "the edited frame's ghost was reused");
        QVERIFY2(ghost_frame->onion_pixmap.width() > 150, "the ghost misses the stick drawn later");
    }

    // A frame left or entered with nothing changed keeps its onion ghost and its thumbnails
    // (MyView::edit_serial, Frame::content_version); an edit through the undo stack, an edit that
    // only refreshes the stick, and an undo that rebuilds the frame each render them again.
    void UneditedFrameKeepsItsGhostAndThumbnails()
    {
        // back to the last frame: the later slots' AddFrame() must append
        struct Restore {
            MyView *v;
            ~Restore(){ onion_skin_sb->setValue(0); v->MoveToFrame(v->my_animation->frame_list.last()); }
        } restore{view};
        AddFrame();
        Frame *first = CurrentFrame();
        StickData *stick = DrawStick(QPointF(300, 150), QPointF(300, 250));
        AddFrame();
        Frame *second = CurrentFrame();
        DrawStick(QPointF(500, 150), QPointF(500, 250));
        onion_skin_sb->setValue(1);
        auto go = [&](Frame *f){ view->MoveToFrame(f); QCoreApplication::processEvents(); };
        auto icon_keys = [&]{
            QList<qint64> keys{ first->frame_icon->cacheKey() };
            for(StickFigure *S : first->stick_figures)
                keys << S->stick_figure_icon->cacheKey();
            return keys;
        };
        go(first);
        go(second);
        const qint64 ghost = first->onion_pixmap.cacheKey();
        go(first);
        const QList<qint64> icons = icon_keys();
        go(second);
        QCOMPARE(first->onion_pixmap.cacheKey(), ghost); // left unedited: not rendered again
        go(first);
        QCOMPARE(icon_keys(), icons);                     // entered unedited: thumbnails kept

        view->StoreUndo();                                // an edit, as a handler makes it
        stick->my_line.translate(40, 0);
        stick->view->Refresh(0);
        go(second);
        QVERIFY2(first->onion_pixmap.cacheKey() != ghost, "the edited frame kept its old ghost");
        go(first);
        QVERIFY2(icon_keys() != icons, "the edited frame kept its old thumbnails");

        const qint64 edited_ghost = first->onion_pixmap.cacheKey();
        stick->my_line.translate(40, 0);                  // an edit that skips the undo stack
        stick->view->Refresh(0);
        go(second);
        QVERIFY2(first->onion_pixmap.cacheKey() != edited_ghost, "a refresh-only edit kept the old ghost");

        go(first);
        const QList<qint64> before_undo = icon_keys();
        view->undo_stack->undo();                          // rebuilds the current frame
        QCoreApplication::processEvents();
        QVERIFY2(icon_keys() != before_undo, "the undo kept the old thumbnails");
    }

    // A FREEHAND canvas is mostly transparent: its onion ghost must keep that alpha. The grey
    // conversion went through Format_Grayscale8, which has no alpha channel, so every transparent
    // canvas pixel came out as an opaque black square on the ghost.
    void OnionSkinOfAFreehandCanvasKeepsItsTransparency()
    {
        struct Restore { ~Restore(){ onion_skin_sb->setValue(0); } } restore;
        AddFrame();
        Frame *ghost_frame = view->my_animation->current_frame;
        StickData *stick = DrawStick(QPointF(300, 150), QPointF(300, 250));
        QImage *canvas = new QImage(40, 40, QImage::Format_ARGB32_Premultiplied);
        canvas->fill(Qt::transparent);
        QPainter(canvas).fillRect(15, 15, 10, 10, QColor(200, 30, 30)); // one painted blob
        stick->stick_type = StickData::FREEHAND;
        stick->stick_img_list << canvas; // owned by the stick
        stick->stick_img = canvas;
        AddFrame();
        onion_skin_sb->setValue(1);
        view->UpdateOnionSkins();
        const QImage ghost = ghost_frame->onion_pixmap.toImage();
        QVERIFY(!ghost.isNull());
        int painted = 0;
        for(int y = 0; y < ghost.height(); y++)
            for(int x = 0; x < ghost.width(); x++)
                if(qAlpha(ghost.pixel(x, y)) != 0)
                    painted++;
        // the canvas is drawn len x len (img scale 1) and the blob is 1/16 of it; an opaque canvas
        // would paint all of it. The ghost itself is cropped to the bounding rect, which is larger.
        const qreal canvas_area = stick->my_line.length() * stick->my_line.length();
        QVERIFY2(painted > 0, "the ghost lost the painted blob");
        QVERIFY2(painted * 4 < canvas_area,
                 qPrintable(QStringLiteral("transparent canvas pixels painted on the ghost: %1 px, canvas %2 px")
                            .arg(painted).arg(canvas_area)));

        // the grey copy is cached (StickGraphicsItem::OnionGreyImg()): an edit to the canvas must
        // reach the next ghost, not the cached grey of the old pixels
        canvas->fill(QColor(200, 30, 30));
        ghost_frame->onion_dirty = true;
        view->UpdateOnionSkins();
        const QImage edited = ghost_frame->onion_pixmap.toImage();
        int edited_painted = 0;
        for(int y = 0; y < edited.height(); y++)
            for(int x = 0; x < edited.width(); x++)
                if(qAlpha(edited.pixel(x, y)) != 0)
                    edited_painted++;
        QVERIFY2(edited_painted > canvas_area * 0.9,
                 qPrintable(QStringLiteral("the ghost kept the cached grey of the old canvas: %1 px, canvas %2 px")
                            .arg(edited_painted).arg(canvas_area)));
    }

    // ============ Stick Nodes movie clips (.nodemc, FOREIGN_FORMATS_MANIFEST.md §1.4) ============
private:
    static void PutBe32(QByteArray &out, quint32 v)
    {
        for (int i = 3; i >= 0; i--)
            out.append(char((v >> (8 * i)) & 0xFF));
    }
    static void PutBe16(QByteArray &out, quint16 v)
    {
        out.append(char(v >> 8));
        out.append(char(v & 0xFF));
    }
    static void PutBeF32(QByteArray &out, float v)
    {
        quint32 u;
        memcpy(&u, &v, 4);
        PutBe32(out, u);
    }
    static void PutBeString(QByteArray &out, const QByteArray &text)
    {
        PutBe32(out, quint32(text.size()));
        out.append(text);
    }
    static void PokeBe32(QByteArray &out, int at, quint32 v)
    {
        for (int i = 0; i < 4; i++)
            out[at + i] = char((v >> (24 - 8 * i)) & 0xFF);
    }
    static void PokeBeF32(QByteArray &out, int at, float v)
    {
        quint32 u;
        memcpy(&u, &v, 4);
        PokeBe32(out, at, u);
    }
    // one node record in the v434/b121 layout, field by field as StkFormat's ReadNode() reads it
    static QByteArray McNodeRecord(qint8 type, qint32 draw, qint32 kids)
    {
        QByteArray r;
        r.append(char(type));
        PutBe32(r, quint32(draw));
        r.append(QByteArray(6, 0));                 // static, stretchy, floaty, smart stretch x2, reset impulse
        r.append(char(1));                          // use_color: the pose colour
        r.append(QByteArray(4, 0));                 // outline, hollow, gradient, reverse gradient
        PutBe16(r, 0);                              // gradient mode
        r.append(char(0));                          // use segment scale
        PutBeF32(r, 0); PutBeF32(r, 0);             // local x/y: the clip's poses rule
        PutBeF32(r, 1); PutBeF32(r, 10); PutBeF32(r, 10); // scale, default length, length
        PutBe32(r, 2); PutBe32(r, 2);               // default thickness, thickness
        PutBe32(r, 0); r.append(char(0)); PutBe16(r, 0);  // curve, circulization, curve precision
        r.append(char(0)); PutBe16(r, 0); r.append(char(0)); // half arc, right triangle, upside down
        PutBeF32(r, 0); PutBeF32(r, 0); PutBeF32(r, 1);   // trapezoid start, end, ratio
        r.append(QByteArray(2, 0)); PutBe16(r, 0);  // rounded ends, polygon vertices
        PutBeF32(r, 0); PutBeF32(r, 0); PutBeF32(r, 0);   // default local, local, default angle
        PutBe32(r, 0xFF000000); PutBe32(r, 0xFF000000); PutBe32(r, 0xFF000000); // colours
        r.append(QByteArray(2, 0));                 // angle locked, lock is main node
        PutBeF32(r, 0); PutBeF32(r, 0); PutBeF32(r, 0);   // lock offset, relative start, figure start
        r.append(char(1)); r.append(char(0));       // relative multiplier, drag locked
        PutBeF32(r, 0); PutBeF32(r, 1);             // drag lock angle, smart stretch multiplier
        PutBe32(r, quint32(kids));
        for (int i = 0; i < kids; i++)
            PutBe32(r, 0);                          // connector flags
        return r;
    }
    // the test library figure "arm": root -> A (draw 1) -> B (draw 2), as a .nodes body
    static QByteArray McArmBody(qint32 version, qint32 build)
    {
        QByteArray body;
        PutBe32(body, quint32(version));
        PutBe32(body, quint32(build));
        PutBeF32(body, 1.0f);
        PutBe32(body, 0xFF000000);
        body += McNodeRecord(-1, 0, 1) + McNodeRecord(0, 1, 1) + McNodeRecord(0, 2, 0);
        PutBe32(body, 0);                           // polyfills
        return body;
    }
    // a figure object of "arm": per node (root first) its relative angle and length, optionally
    // its curve; coordinates are Stick Nodes' own, y up
    static QByteArray McArmObject(qint32 id, float scale, QPointF at, const QList<QPair<float, float>> &poses,
                                  const QList<qint32> &curves = {})
    {
        QByteArray o;
        PutBe32(o, 0);
        PutBe32(o, 0);
        PutBe32(o, quint32(id));
        QByteArray head(96, 0);
        PokeBeF32(head, 0, scale);
        PokeBeF32(head, 83, float(at.x()));
        PokeBeF32(head, 87, float(at.y()));
        PokeBe32(head, 91, 0xFF000000);
        o += head;
        for (int i = 0; i < poses.count(); i++) {
            QByteArray r(83, 0);
            PokeBeF32(r, 34, 1.0f);
            PokeBeF32(r, 38, poses[i].second);
            PokeBe32(r, 42, 3);
            PokeBeF32(r, 46, poses[i].first);
            PokeBe32(r, 58, 0xFF0000FF);            // ABGR: red
            PokeBe32(r, 77, quint32(curves.value(i, 0)));
            o += r;
        }
        return o + QByteArray(24, 0);
    }
    static QByteArray McSpriteObject(qint32 sprite, qint32 id, float scale, QPointF at, float angle)
    {
        QByteArray o;
        PutBe32(o, 2);
        PutBe32(o, quint32(sprite));
        PutBe32(o, quint32(id));
        QByteArray body(157, 0);                    // v430+: with the 8 distortion floats
        PokeBeF32(body, 84, scale);
        PokeBeF32(body, 88, scale);
        PokeBeF32(body, 124, 0.5f);
        PokeBeF32(body, 128, 0.5f);
        PokeBeF32(body, 132, float(at.x()));
        PokeBeF32(body, 136, float(at.y()));
        PokeBeF32(body, 140, angle);
        return o + body;
    }
    // joins: {child object index, parent object id, parent node draw index}
    static QByteArray McFrame(const QList<QByteArray> &objects, const QList<QList<qint32>> &joins)
    {
        QByteArray f;
        PutBeF32(f, 1); PutBeF32(f, 0); PutBeF32(f, 1); PutBe32(f, 0xFFFFFFFF);
        PutBe32(f, quint32(objects.count()));
        for (const QByteArray &object : objects)
            f += object;
        PutBe32(f, quint32(joins.count()));
        for (const QList<qint32> &join : joins) {
            for (qint32 v : join)
                PutBe32(f, quint32(v));
            PutBeF32(f, 0);
        }
        return f;
    }
    // library: "arm" (or @p library: a .nodes body plus its connector table); sprites: "red" (2x1)
    // and "blue" (1x2)
    static QByteArray McClip(qint32 version, const QList<QByteArray> &frames,
                             const QByteArray &library = QByteArray())
    {
        QByteArray p;
        PutBe32(p, quint32(version));
        PutBe32(p, 121);
        PutBeString(p, "test clip");
        PutBe32(p, quint32(frames.count()));
        PutBe32(p, 1);                              // library figures
        PutBe32(p, 2);                              // sprites
        PutBe32(p, 0);
        PutBe32(p, 0);                              // embedded images
        PutBe32(p, 0); PutBe32(p, 0);               // their width, height
        PutBe32(p, 10); PutBe32(p, 5); PutBe32(p, 0); PutBe16(p, 0);
        PutBeString(p, "arm");
        if (library.isEmpty()) {
            p += McArmBody(434, 121);
            PutBe32(p, 0);                          // connectors
        } else {
            p += library;
        }
        const QList<QPair<QByteArray, QSize>> sprites{{"red", QSize(2, 1)}, {"blue", QSize(1, 2)}};
        for (int s = 0; s < sprites.count(); s++) {
            p.append(char(0));
            PutBeString(p, sprites[s].first);
            PutBe32(p, quint32(s + 1));
            p.append(char(1)); p.append(char(1));
            PutBeF32(p, 0.5f); PutBeF32(p, 0.5f); PutBeF32(p, 1); PutBeF32(p, 1);
            p.append(char(1));
            const QSize size = sprites[s].second;
            PutBe32(p, quint32(size.width()));
            PutBe32(p, quint32(size.height()));
            PutBe32(p, quint32(size.width() * size.height() * 4));
            for (int i = 0; i < size.width() * size.height(); i++)
                p += s == 0 ? QByteArray("\xff\x00\x00\xff", 4) : QByteArray("\x00\x00\xff\xff", 4);
        }
        for (const QByteArray &frame : frames)
            p += frame;
        return p;
    }
    QString WriteMovieClip(const QByteArray &payload)
    {
        z_stream zs;
        memset(&zs, 0, sizeof(zs));
        deflateInit2(&zs, 6, Z_DEFLATED, 16 + MAX_WBITS, 8, Z_DEFAULT_STRATEGY);
        QByteArray gz(int(deflateBound(&zs, uLong(payload.size()))) + 64, 0);
        zs.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(payload.constData()));
        zs.avail_in = uInt(payload.size());
        zs.next_out = reinterpret_cast<Bytef *>(gz.data());
        zs.avail_out = uInt(gz.size());
        deflate(&zs, Z_FINISH);
        gz.resize(int(zs.total_out));
        deflateEnd(&zs);
        return WriteTempFile(QByteArray("\x01\x02\x03\x04\x05\x06\x07\x08\x09", 9) + gz);
    }
    // two frames: the arm bends (A 0 -> 90 degrees) and the sprite on B's end swaps red -> blue
    QByteArray TwoFrameArmClip(bool second_frame_has_sprite = true)
    {
        QByteArray f1 = McFrame({McArmObject(7, 2, QPointF(100, 100), {{0, 0}, {0, 10}, {90, 5}}),
                                 McSpriteObject(0, 9, 4, QPointF(120, 110), 0)},
                                {{1, 7, 2}});
        QByteArray f2 = second_frame_has_sprite
                ? McFrame({McArmObject(7, 2, QPointF(100, 100), {{0, 0}, {90, 10}, {90, 5}}),
                           McSpriteObject(1, 9, 4, QPointF(90, 120), 0)},
                          {{1, 7, 2}})
                : McFrame({McArmObject(7, 2, QPointF(100, 100), {{0, 0}, {90, 10}, {90, 5}})}, {});
        return McClip(434, {f1, f2});
    }

private slots:
    // Kakyoin.nodes (4.3.4, build 121) is an uncompressed big-endian file newer than the old
    // 403/b72 gate; its connector table (count 0) used to trigger the trailing-data warning
    void NodesV434FileImportsWithoutTrailingWarning()
    {
        QByteArray file = McArmBody(434, 121);
        PutBe32(file, 0);                           // connector table: empty
        QStringList warnings;
        QString error;
        StickFigureData *figure = StkFormat::ImportNodes(WriteTempFile(file), QPointF(0, 0), &warnings, &error);
        QVERIFY2(figure, qPrintable(error));
        QCOMPARE(figure->stick_list.count(), 2);
        QVERIFY2(warnings.filter("Trailing").isEmpty(), qPrintable(warnings.join("; ")));
        delete figure;

        QByteArray newer = McArmBody(434, 122);
        PutBe32(newer, 0);
        QVERIFY(!StkFormat::ImportNodes(WriteTempFile(newer), QPointF(0, 0), &warnings, &error));
        QVERIFY2(error.contains("newer"), qPrintable(error));
    }

    // A Stick Nodes gradient segment imports as an ObjectMode gradient from its gradient colour at the
    // parent joint to its colour at the child (measured on sticknodes.com clip thumbnails);
    // reverse_gradient swaps the ends and gradient mode 0 (sideways) runs it across the segment. Rendered for the normal case, on a diagonal segment,
    // because the direction on the canvas comes from AlignBrush() turning the box with the stick.
    void NodesGradientSegmentImportsAsAGradient()
    {
        auto file_with = [this](bool reverse, char mode) {
            QByteArray file;
            PutBe32(file, 434);
            PutBe32(file, 121);
            PutBeF32(file, 1.0f);
            PutBe32(file, 0xFF000000);
            file += McNodeRecord(-1, 0, 1);
            QByteArray segment = McNodeRecord(0, 1, 0);
            segment[14] = 1;                                // use_gradient
            segment[15] = char(reverse);                    // reverse_gradient
            segment[17] = mode;                             // gradient mode, low byte of the i16
            PokeBeF32(segment, 19, 60);                     // local x/y: a diagonal segment
            PokeBeF32(segment, 23, 30);
            PokeBe32(segment, 43, 12);                      // thickness: wide enough to sample
            PokeBe32(segment, 86, 0xFF0000FF);              // colour, ABGR: red
            PokeBe32(segment, 90, 0xFFFF0000);              // gradient colour: blue
            file += segment;
            PutBe32(file, 0);                               // polyfills
            PutBe32(file, 0);                               // connector table
            return WriteTempFile(file);
        };
        const QGradientStops red_to_blue{{0.0, QColor(Qt::red)}, {1.0, QColor(Qt::blue)}};
        const QGradientStops blue_to_red{{0.0, QColor(Qt::blue)}, {1.0, QColor(Qt::red)}};
        QStringList warnings;
        QString error;

        StickFigureData *figure = StkFormat::ImportNodes(file_with(false, 1), QPointF(100, 100),
                                                         &warnings, &error);
        QVERIFY2(figure, qPrintable(error));
        QCOMPARE(figure->stick_list.count(), 1);
        StickData *stick = figure->stick_list.first();
        QCOMPARE(stick->stick_type, StickData::LINE);
        const QGradient *fade = stick->pen.brush().gradient();
        QVERIFY(fade != nullptr);
        QCOMPARE(fade->coordinateMode(), QGradient::ObjectMode);
        QCOMPARE(fade->stops(), blue_to_red);
        QVERIFY2(warnings.filter("gradient").isEmpty(), qPrintable(warnings.join("; ")));
        QColor near_p1, near_p2;
        {
            QGraphicsScene render_scene; // destroyed (with the view) before the data it wraps
            render_scene.setSceneRect(0, 0, 200, 200);
            render_scene.addItem(new StickGraphicsItem(stick));
            QImage img(200, 200, QImage::Format_ARGB32);
            img.fill(Qt::white);
            QPainter painter(&img);
            render_scene.render(&painter, QRectF(0, 0, 200, 200), QRectF(0, 0, 200, 200));
            painter.end();
            near_p1 = img.pixelColor(stick->my_line.pointAt(0.15).toPoint());
            near_p2 = img.pixelColor(stick->my_line.pointAt(0.85).toPoint());
        }
        QVERIFY2(near_p1.blue() > near_p1.red() + 60, qPrintable(near_p1.name()));
        QVERIFY2(near_p2.red() > near_p2.blue() + 60, qPrintable(near_p2.name()));
        delete figure;

        figure = StkFormat::ImportNodes(file_with(true, 1), QPointF(100, 100), &warnings, &error);
        QVERIFY2(figure, qPrintable(error));
        QCOMPARE(figure->stick_list.first()->pen.brush().gradient()->stops(), red_to_blue);
        delete figure;

        figure = StkFormat::ImportNodes(file_with(false, 0), QPointF(100, 100), &warnings, &error);
        QVERIFY2(figure, qPrintable(error));
        const QGradient *across = figure->stick_list.first()->pen.brush().gradient();
        QVERIFY(across != nullptr && across->type() == QGradient::LinearGradient);
        QCOMPARE(static_cast<const QLinearGradient *>(across)->start(), QPointF(0, 0.5));
        QCOMPARE(static_cast<const QLinearGradient *>(across)->finalStop(), QPointF(1, 0.5));
        delete figure;
    }

    // use_segment_scale multiplies one node's length and thickness by its scale, not its children's
    // (Kratos' beard is a 30-node chain, every node at 0.5: inherited, it would vanish). The .nodes
    // record carries it at bytes 18/27, a .nodemc pose at bytes 33/34.
    void NodesSegmentScaleScalesOnlyItsNode()
    {
        QByteArray file;
        PutBe32(file, 434);
        PutBe32(file, 121);
        PutBeF32(file, 1.0f);
        PutBe32(file, 0xFF000000);
        file += McNodeRecord(-1, 0, 1);
        QByteArray a = McNodeRecord(0, 1, 1);           // A: 40 up, thickness 10, segment scale 0.5
        a[18] = 1;
        PokeBeF32(a, 19, 0);
        PokeBeF32(a, 23, 40);
        PokeBeF32(a, 27, 0.5f);
        PokeBe32(a, 43, 10);
        QByteArray b = McNodeRecord(0, 2, 0);           // B: child of A, 30 right, thickness 4
        PokeBeF32(b, 19, 30);
        PokeBeF32(b, 23, 0);
        PokeBe32(b, 43, 4);
        file += a + b;
        PutBe32(file, 0);                               // polyfills
        PutBe32(file, 0);                               // connector table
        QStringList warnings;
        QString error;
        StickFigureData *figure = StkFormat::ImportNodes(WriteTempFile(file), QPointF(100, 100),
                                                         &warnings, &error);
        QVERIFY2(figure, qPrintable(error));
        QCOMPARE(figure->stick_list.count(), 2);
        const StickData *sa = figure->stick_list[0], *sb = figure->stick_list[1];
        QVERIFY2(qAbs(sa->my_line.length() - 20) < 1e-4, qPrintable(QString::number(sa->my_line.length())));
        QVERIFY(qAbs(sa->pen.widthF() - 5) < 1e-6);
        QVERIFY2(qAbs(sb->my_line.length() - 30) < 1e-4, qPrintable(QString::number(sb->my_line.length())));
        QVERIFY(qAbs(sb->pen.widthF() - 4) < 1e-6);
        QVERIFY(QLineF(sa->my_line.p2(), sb->my_line.p1()).length() < 1e-6);
        delete figure;

        // the clip: A's pose (node 1) scaled 0.5, B's not; both 10 long and 3 thick in the record
        QByteArray object = McArmObject(7, 2, QPointF(100, 100), {{0, 0}, {0, 10}, {90, 10}});
        object[12 + 96 + 83 + 33] = 1;
        PokeBeF32(object, 12 + 96 + 83 + 34, 0.5f);
        StkFormat::NodemcClip clip;
        QVERIFY2(StkFormat::ImportNodemc(WriteMovieClip(McClip(434, {McFrame({object}, {})})),
                                         QRectF(0, 0, 2000, 2000), &clip, &warnings, &error),
                 qPrintable(error));
        const QList<StickData *> &sticks = clip.frames[0][0]->stick_list;
        QCOMPARE(sticks.count(), 2);
        const double ratio = sticks[0]->my_line.length() / sticks[1]->my_line.length();
        QVERIFY2(qAbs(ratio - 0.5) < 1e-4, qPrintable(QString::number(ratio)));
        QVERIFY(qAbs(sticks[0]->pen.widthF() / sticks[1]->pen.widthF() - 0.5) < 1e-4);
    }

    // Measured on the M1-Abrams clip thumbnail: a right triangle (right_triangle_direction -1/1) puts
    // its tip on the edge of that side, not on the segment (-1 = the screen-left of P1 -> P2; its
    // turret corners left white wedges as isosceles triangles). A dot's gradient (a zero-length
    // circle, the thickness its diameter) spans the dot along the node: an ObjectMode gradient on
    // the near-zero-length line painted it one flat end colour (the road wheels' rims).
    void NodesRightTriangleAndDotGradient()
    {
        auto file_with = [this](const QByteArray &node) {
            QByteArray file;
            PutBe32(file, 434);
            PutBe32(file, 121);
            PutBeF32(file, 1.0f);
            PutBe32(file, 0xFF000000);
            file += McNodeRecord(-1, 0, 1) + node;
            PutBe32(file, 0);                           // polyfills
            PutBe32(file, 0);                           // connector table
            return WriteTempFile(file);
        };
        QStringList warnings;
        QString error;
        for (int side : {-1, 1}) {
            QByteArray triangle = McNodeRecord(3, 1, 0); // 60 right, 20 thick
            PokeBeF32(triangle, 19, 60);
            PokeBeF32(triangle, 23, 0);
            PokeBe32(triangle, 43, 20);
            triangle[55] = char(side < 0 ? 0xFF : 0x00); // right_triangle_direction, an i16
            triangle[56] = char(side < 0 ? 0xFF : 0x01);
            StickFigureData *figure = StkFormat::ImportNodes(file_with(triangle), QPointF(100, 100),
                                                             &warnings, &error);
            QVERIFY2(figure, qPrintable(error));
            const StickData *stick = figure->stick_list.first();
            QCOMPARE(stick->stick_type, StickData::POLYGON);
            QCOMPARE(stick->polygon_points.count(), 3);
            const QPointF tip = stick->PolygonTransform().map(stick->polygon_points[2]);
            const QPointF expected = stick->my_line.p2() + QPointF(0, side < 0 ? -10 : 10); // y down
            QVERIFY2(QLineF(tip, expected).length() < 1e-3,
                     qPrintable(QString("%1,%2").arg(tip.x()).arg(tip.y())));
            delete figure;
        }

        QByteArray dot = McNodeRecord(2, 1, 0);         // zero-length circle, 40 thick: a dot
        dot[14] = 1;                                    // use_gradient, mode 1 (along)
        dot[17] = 1;
        PokeBe32(dot, 43, 40);
        PokeBe32(dot, 86, 0xFF0000FF);                  // colour, ABGR: red
        PokeBe32(dot, 90, 0xFFFF0000);                  // gradient colour: blue
        StickFigureData *figure = StkFormat::ImportNodes(file_with(dot), QPointF(100, 100),
                                                         &warnings, &error);
        QVERIFY2(figure, qPrintable(error));
        StickData *stick = figure->stick_list.first();
        QCOMPARE(stick->stick_type, StickData::LINE);
        const QGradient *fade = stick->pen.brush().gradient();
        QVERIFY(fade != nullptr && fade->type() == QGradient::LinearGradient);
        QCOMPARE(fade->coordinateMode(), QGradient::LogicalMode);
        QCOMPARE(static_cast<const QLinearGradient *>(fade)->start(), QPointF(0, -20));
        QCOMPARE(static_cast<const QLinearGradient *>(fade)->finalStop(), QPointF(0, 20));
        QColor top, bottom;                             // no direction: the hair points down
        {
            QGraphicsScene render_scene; // destroyed (with the view) before the data it wraps
            render_scene.setSceneRect(0, 0, 200, 200);
            render_scene.addItem(new StickGraphicsItem(stick));
            QImage img(200, 200, QImage::Format_ARGB32);
            img.fill(Qt::white);
            QPainter painter(&img);
            render_scene.render(&painter, QRectF(0, 0, 200, 200), QRectF(0, 0, 200, 200));
            painter.end();
            top = img.pixelColor((stick->my_line.p1() + QPointF(0, -15)).toPoint());
            bottom = img.pixelColor((stick->my_line.p1() + QPointF(0, 15)).toPoint());
        }
        QVERIFY2(top.blue() > top.red() + 60, qPrintable(top.name()));
        QVERIFY2(bottom.red() > bottom.blue() + 60, qPrintable(bottom.name()));
        delete figure;
    }

    // A Stick Nodes ellipse (type 5) is as long as its segment and as wide as its thickness, with
    // no outline ring: read as a full circle, Kakyoin's eye and hair locks became round blobs.
    void NodesEllipseIsAsWideAsItsThickness()
    {
        QByteArray file;
        PutBe32(file, 434);
        PutBe32(file, 121);
        PutBeF32(file, 1.0f);
        PutBe32(file, 0xFF000000);
        file += McNodeRecord(-1, 0, 1);
        QByteArray ellipse = McNodeRecord(5, 1, 0);
        PokeBeF32(ellipse, 19, 60);                     // local x/y: a horizontal 60 px segment
        PokeBeF32(ellipse, 23, 0);
        PokeBe32(ellipse, 43, 12);                      // thickness = the ellipse's width
        PokeBe32(ellipse, 86, 0xFF0000FF);              // colour, ABGR: red
        file += ellipse;
        PutBe32(file, 0);                               // polyfills
        PutBe32(file, 0);                               // connector table
        QStringList warnings;
        QString error;
        StickFigureData *figure = StkFormat::ImportNodes(WriteTempFile(file), QPointF(100, 100),
                                                         &warnings, &error);
        QVERIFY2(figure, qPrintable(error));
        StickData *stick = figure->stick_list.first();
        QCOMPARE(stick->stick_type, StickData::CIRCLE);
        QCOMPARE(stick->pen.style(), Qt::NoPen);
        QVERIFY(qAbs(stick->img_w_scale - 12.0 / 60.0) < 1e-4);
        QColor centre, across;
        {
            QGraphicsScene render_scene; // destroyed (with the view) before the data it wraps
            render_scene.setSceneRect(0, 0, 200, 200);
            render_scene.addItem(new StickGraphicsItem(stick));
            QImage img(200, 200, QImage::Format_ARGB32);
            img.fill(Qt::white);
            QPainter painter(&img);
            render_scene.render(&painter, QRectF(0, 0, 200, 200), QRectF(0, 0, 200, 200));
            painter.end();
            const QPointF mid = stick->my_line.center();
            centre = img.pixelColor(mid.toPoint());
            across = img.pixelColor((mid + QPointF(0, 15)).toPoint()); // inside a 60 px circle
        }
        QCOMPARE(centre, QColor(Qt::red));
        QCOMPARE(across, QColor(Qt::white));
        delete figure;
    }

    // Measured on sticknodes.com thumbnails: a half-arc circle is centred on its segment's start with
    // the segment as radius (My-Pokeball's white half); a polyfill's anchor node is its outline's first
    // vertex (Electric-Guitar-Explorer's lower wing), and an edge along a curved segment follows its
    // arc, whose sagitta is the curve value in figure units (Altiwyres-Face's pupils).
    void NodesHalfArcAndPolyfillOutline()
    {
        QByteArray file;
        PutBe32(file, 434);
        PutBe32(file, 121);
        PutBeF32(file, 1.0f);
        PutBe32(file, 0xFF000000);
        file += McNodeRecord(-1, 0, 1);
        QByteArray half = McNodeRecord(2, 1, 1);        // A: half-arc circle, 40 up
        PokeBeF32(half, 19, 0);
        PokeBeF32(half, 23, 40);
        PokeBe32(half, 43, 0);
        half[54] = 1;                                   // half_arc
        file += half;
        QByteArray curved = McNodeRecord(0, 2, 0);      // B: child of A, 30 right, curve 10
        PokeBeF32(curved, 19, 30);
        PokeBeF32(curved, 23, 0);
        PokeBe32(curved, 47, 10);
        file += curved;
        PutBe32(file, 1);                               // one polyfill: anchor A, vertex B
        PutBe32(file, 1);
        PutBe32(file, 0xFF0000FF);
        file.append(char(1));
        PutBe32(file, 1);
        PutBe32(file, 2);
        PutBe32(file, 0);                               // connector table
        QStringList warnings;
        QString error;
        StickFigureData *figure = StkFormat::ImportNodes(WriteTempFile(file), QPointF(100, 100),
                                                         &warnings, &error);
        QVERIFY2(figure, qPrintable(error));
        QCOMPARE(figure->stick_list.count(), 3);
        StickData *a = figure->stick_list[0], *b = figure->stick_list[1], *fill = figure->stick_list[2];
        QCOMPARE(a->stick_type, StickData::POLYGON);
        const QPointF along = (a->my_line.p2() - a->my_line.p1()) / a->my_line.length();
        double reach = 0;
        for (const QPointF &local : a->polygon_points) {
            const QPointF d = a->PolygonTransform().map(local) - a->my_line.p1();
            QVERIFY(QPointF::dotProduct(d, along) > -1e-6); // only the half toward P2
            reach = qMax(reach, QLineF(QPointF(), d).length());
        }
        QVERIFY2(qAbs(reach - 40) < 1e-3, qPrintable(QString::number(reach)));
        QCOMPARE(b->stick_type, StickData::MULTILINE);
        QCOMPARE(fill->stick_type, StickData::POLYGON);
        QCOMPARE(fill->polygon_points.count(), 2 + 8);  // A's end, B's 8 arc points, B's end
        double bulge = 0;                               // y up: positive bulges up on screen
        for (const QPointF &local : fill->polygon_points)
            bulge = qMax(bulge, b->my_line.y1() - fill->PolygonTransform().map(local).y());
        QVERIFY2(bulge > 9.5 && bulge <= 10 + 1e-6, qPrintable(QString::number(bulge)));
        delete figure;
    }

    // A connector node is drawn glued to the node the figure's connector table pairs it with, its
    // branch moved along; the pose records keep the unglued position (the Glock 19 clip's sight
    // rail sat under the frame). Library: root -> A (draw 1) -> B (draw 2, connector), root -> C
    // (draw 3); the table glues B to C.
    void NodemcConnectorIsGluedToItsPartner()
    {
        QByteArray library;
        PutBe32(library, 434);
        PutBe32(library, 121);
        PutBeF32(library, 1.0f);
        PutBe32(library, 0xFF000000);
        library += McNodeRecord(-1, 0, 2);
        QByteArray a = McNodeRecord(0, 1, 1);
        PokeBe32(a, a.size() - 4, 1);               // its one child, B, is a connector
        library += a + QByteArray(29, 0)            // B's connector prefix (b>=65 layout)
                + McNodeRecord(0, 2, 0) + McNodeRecord(0, 3, 0);
        PutBe32(library, 0);                        // polyfills
        PutBe32(library, 1);                        // connector table: B glued to C
        PutBe32(library, 2);
        PutBe32(library, 3);
        // poses: A along +x (10), B turned 90 degrees off A (5), C back along -x (10)
        QByteArray object = McArmObject(7, 2, QPointF(100, 100), {{0, 0}, {0, 10}, {90, 5}, {180, 10}});
        object.insert(12 + 96 + 83 * 3, QByteArray(20, 0)); // B's pose record carries 20 more bytes

        StkFormat::NodemcClip clip;
        QStringList warnings;
        QString error;
        QVERIFY2(StkFormat::ImportNodemc(WriteMovieClip(McClip(434, {McFrame({object}, {})}, library)),
                                         QRectF(0, 0, 2000, 2000), &clip, &warnings, &error),
                 qPrintable(error));
        QCOMPARE(clip.frames.count(), 1);
        const QList<StickData *> &sticks = clip.frames[0][0]->stick_list;
        QCOMPARE(sticks.count(), 3);                // A, B, C
        QVERIFY(QLineF(sticks[1]->my_line.p2(), sticks[2]->my_line.p2()).length() < 1e-6); // B on C
        QVERIFY(QLineF(sticks[0]->my_line.p2(), sticks[1]->my_line.p1()).length() < 1e-6); // still on A
        QVERIFY(QLineF(sticks[0]->my_line.p2(), sticks[1]->my_line.p2()).length() > 1);    // stretched
    }

    void NodemcClipImportsPosesSpritesAndVariations()
    {
        StkFormat::NodemcClip clip;
        QStringList warnings;
        QString error;
        QVERIFY2(StkFormat::ImportNodemc(WriteMovieClip(TwoFrameArmClip()), QRectF(0, 0, 2000, 2000),
                                         &clip, &warnings, &error), qPrintable(error));
        QCOMPARE(clip.frames.count(), 2);
        QVERIFY(clip.consistent);
        QCOMPARE(clip.layer_names, QStringList{"arm"});
        for (int k = 0; k < 2; k++) {
            QCOMPARE(clip.frames[k].count(), 1);
            StickFigureData *arm = clip.frames[k][0];
            QCOMPARE(arm->stick_list.count(), 3);
            StickData *a = arm->master_stick, *b = arm->stick_list[1], *sprite = arm->stick_list[2];
            QCOMPARE(a, arm->stick_list[0]);
            QVERIFY(qAbs(a->my_line.length() - 20) < 1e-3); // length 10 x object scale 2
            QCOMPARE(b->parent, a);
            QVERIFY(QLineF(b->my_line.p1(), a->my_line.p2()).length() < 1e-3);
            // B: +90 on A's absolute angle, counter-clockwise in Stick Nodes' y up, mirrored to SAM's
            // y down: A right -> B up on screen (frame 1), A up -> B left (frame 2)
            const QPointF b_step = b->my_line.p2() - b->my_line.p1();
            const QPointF expected = k == 0 ? QPointF(0, -10) : QPointF(-10, 0);
            QVERIFY2(QLineF(b_step, expected).length() < 1e-3,
                     qPrintable(QStringLiteral("frame %1: B goes (%2, %3)").arg(k + 1).arg(b_step.x()).arg(b_step.y())));
            // the sprite: an IMAGE hung on B's end, one stick variation per sprite of the object
            QCOMPARE(sprite->stick_type, StickData::IMAGE);
            QCOMPARE(sprite->parent, b);
            QVERIFY(QLineF(sprite->my_line.p1(), b->my_line.p2()).length() < 1e-3);
            QCOMPARE(sprite->variations.names, (QStringList{"red", "blue"}));
            QCOMPARE(sprite->variations.active, k);
            QVERIFY(sprite->variations.snapshots[k] == nullptr);
            QVERIFY(sprite->variations.snapshots[1 - k] != nullptr);
            QVERIFY(sprite->stick_img && !sprite->stick_img->isNull());
        }
        // red is 2x1 at scale 4: drawn 8 x 4, the line as long as the longer side
        StickData *red = clip.frames[0][0]->stick_list[2];
        QVERIFY(qAbs(red->my_line.length() - 8) < 1e-3);
        QVERIFY(qAbs(red->img_w_scale - 1) < 1e-4 && qAbs(red->img_h_scale - 1) < 1e-4);
        QCOMPARE(red->stick_img->size(), QSize(2, 1));

        // folded into one frame: one figure variation per clip frame, the first shown
        QList<StickFigureData *> folded = StkFormat::NodemcLayersAsVariations(clip, {0});
        QCOMPARE(folded.count(), 1);
        QCOMPARE(folded[0]->variations.names, (QStringList{"Frame 1", "Frame 2"}));
        QCOMPARE(folded[0]->variations.active, 0);
        QVERIFY(folded[0]->variations.snapshots[0] == nullptr);
        StickFigureData *second = folded[0]->variations.snapshots[1];
        QVERIFY(second != nullptr);
        QCOMPARE(second->stick_list.count(), 3);
        QVERIFY(QLineF(second->master_stick->my_line.p1(), QPointF(0, 0)).length() < 1e-3);
        QCOMPARE(folded[0]->stick_list[2]->variations.names.count(), 2); // stick variations survive
        qDeleteAll(folded);

        // a pure-data frame takes the layers on top of its own
        FrameData frame;
        AppendFigureToFrame(frame, new StickFigureData());
        AppendFigureToFrame(frame, clip.frames[1][0]->Clone());
        QCOMPARE(frame.stick_figures.count(), 2);
        QCOMPARE(frame.total_sticks.count(), 3);
        QCOMPARE(frame.total_sticks[2]->order, 2);
        QCOMPARE(frame.num_of_items, 3);
    }

    // a curved segment (curve = the arc's sagitta in figure units, positive to the left of the
    // segment in Stick Nodes' y up) becomes a MULTILINE through the arc; a sprite turned 90 degrees
    // counter-clockwise turns the same way on screen
    void NodemcCurvedSegmentsBecomeArcs()
    {
        QByteArray f1 = McFrame({McArmObject(7, 1, QPointF(100, 100), {{0, 0}, {0, 10}, {90, 10}}, {0, 0, 5}),
                                 McSpriteObject(0, 9, 4, QPointF(110, 110), 90)},
                                {{1, 7, 2}});
        StkFormat::NodemcClip clip;
        QStringList warnings;
        QString error;
        QVERIFY2(StkFormat::ImportNodemc(WriteMovieClip(McClip(434, {f1})), QRectF(0, 0, 2000, 2000),
                                         &clip, &warnings, &error), qPrintable(error));
        StickFigureData *arm = clip.frames[0][0];
        StickData *a = arm->stick_list[0], *b = arm->stick_list[1], *sprite = arm->stick_list[2];
        QCOMPARE(a->stick_type, StickData::LINE);   // curve 0 stays a line
        QCOMPARE(b->stick_type, StickData::MULTILINE);
        QCOMPARE(b->polygon_points.count(), 8);
        QCOMPARE(b->vertex_widths.count(), 10);
        QCOMPARE(b->vertex_curvatures.count(), 10);
        QCOMPARE(b->vertex_caps.count(), 10);
        // the chord goes up on screen (raw: up in y up); its left is -x, the sagitta 5 px (a half
        // circle on the 10 px chord; the 8 samples peak just under it)
        QVERIFY(qAbs(b->my_line.dx()) < 1e-3 && b->my_line.dy() < 0);
        const QTransform to_scene = b->PolygonTransform();
        double deepest = 0;
        for (const QPointF &local : b->polygon_points) {
            const double offset = to_scene.map(local).x() - b->my_line.x1();
            QVERIFY2(offset < 0, qPrintable(QString::number(offset)));
            deepest = qMin(deepest, offset);
        }
        QVERIFY2(deepest < -4.5 && deepest >= -5.0 - 1e-6, qPrintable(QString::number(deepest)));
        QCOMPARE(sprite->parent, b);                // hangs on B's end, the arc does not move it
        QVERIFY(QLineF(sprite->my_line.p1(), b->my_line.p2()).length() < 1e-3);
        // upright an IMAGE line points down; turned 90 counter-clockwise it points right
        QVERIFY2(sprite->my_line.dx() > 0 && qAbs(sprite->my_line.dy()) < 1e-3,
                 qPrintable(QStringLiteral("(%1, %2)").arg(sprite->my_line.dx()).arg(sprite->my_line.dy())));
        QVERIFY(warnings.filter("curved").isEmpty());
    }

    // The clip's frame is Stick Nodes' 1920x1080 stage (y up from its bottom-left corner): it maps
    // onto the canvas, scaled down only, and an object parked off the stage (Kit Bodega's spare
    // parts) stays off the canvas instead of shrinking the clip.
    void NodemcStageMapsOntoTheCanvas()
    {
        QByteArray f1 = McFrame({McArmObject(7, 2, QPointF(960, 540), {{0, 0}, {0, 10}, {90, 5}}),
                                 McArmObject(8, 2, QPointF(5000, -3000), {{0, 0}, {0, 10}, {90, 5}})},
                                {});
        StkFormat::NodemcClip clip;
        QStringList warnings;
        QString error;
        QVERIFY2(StkFormat::ImportNodemc(WriteMovieClip(McClip(434, {f1})), QRectF(0, 0, 1920, 1080),
                                         &clip, &warnings, &error), qPrintable(error));
        QCOMPARE(clip.frames[0].count(), 2);
        const StickData *on_stage = clip.frames[0][0]->master_stick;
        QVERIFY(QLineF(on_stage->my_line.p1(), QPointF(960, 540)).length() < 1e-3);
        QVERIFY(qAbs(on_stage->my_line.length() - 20) < 1e-3); // not shrunk by the far object
        const QPointF far = clip.frames[0][1]->master_stick->my_line.p1();
        QVERIFY(QLineF(far, QPointF(5000, 1080 + 3000)).length() < 1e-3); // y mirrored about the stage

        StkFormat::NodemcClip half;                     // a half-size canvas: the stage at 0.5
        QVERIFY2(StkFormat::ImportNodemc(WriteMovieClip(McClip(434, {f1})), QRectF(0, 0, 960, 540),
                                         &half, &warnings, &error), qPrintable(error));
        const StickData *scaled = half.frames[0][0]->master_stick;
        QVERIFY(QLineF(scaled->my_line.p1(), QPointF(480, 270)).length() < 1e-3);
        QVERIFY(qAbs(scaled->my_line.length() - 10) < 1e-3);
    }

    void NodemcInconsistentAndRefusedClips()
    {
        QStringList warnings;
        QString error;
        // the sprite vanishes in frame 2: the layers differ, nothing can be offered per layer
        StkFormat::NodemcClip clip;
        QVERIFY2(StkFormat::ImportNodemc(WriteMovieClip(TwoFrameArmClip(false)), QRectF(0, 0, 2000, 2000),
                                         &clip, &warnings, &error), qPrintable(error));
        QCOMPARE(clip.frames.count(), 2);
        QVERIFY(!clip.consistent);
        QVERIFY(clip.layer_names.isEmpty());
        QCOMPARE(clip.frames[1][0]->stick_list.count(), 2);

        // a clip bigger than the canvas is scaled down to fit, one factor for every frame
        StkFormat::NodemcClip small;
        QVERIFY2(StkFormat::ImportNodemc(WriteMovieClip(TwoFrameArmClip()), QRectF(0, 0, 10, 10),
                                         &small, &warnings, &error), qPrintable(error));
        const double factor = small.frames[0][0]->master_stick->my_line.length() / 20.0;
        QVERIFY2(factor < 1 && factor > 0, qPrintable(QString::number(factor)));
        QVERIFY(qAbs(small.frames[1][0]->master_stick->my_line.length() / 20.0 - factor) < 1e-6);

        // refused: truncated, trailing garbage, newer version; the clip is left as it was
        const QByteArray payload = TwoFrameArmClip();
        StkFormat::NodemcClip untouched;
        error.clear();
        QVERIFY(!StkFormat::ImportNodemc(WriteMovieClip(payload.left(payload.size() - 1)), QRectF(0, 0, 100, 100),
                                         &untouched, &warnings, &error));
        QVERIFY(!error.isEmpty());
        QVERIFY(untouched.frames.isEmpty());
        error.clear();
        QVERIFY(!StkFormat::ImportNodemc(WriteMovieClip(payload + QByteArray(4, 0)), QRectF(0, 0, 100, 100),
                                         &untouched, &warnings, &error));
        QVERIFY2(error.contains("does not end"), qPrintable(error));
        QByteArray newer = payload;
        PokeBe32(newer, 0, 435);
        QVERIFY(!StkFormat::ImportNodemc(WriteMovieClip(newer), QRectF(0, 0, 100, 100), &untouched, &warnings, &error));
        QVERIFY2(error.contains("newer"), qPrintable(error));
        QVERIFY(!StkFormat::ImportNodemc(WriteTempFile(QByteArray(64, 1)), QRectF(0, 0, 100, 100),
                                         &untouched, &warnings, &error));
        QVERIFY(untouched.frames.isEmpty());
    }

    // replicates the frames branch of MyMainWindow::ImportMovieClip() (mymainwindow.cpp): the
    // rebuilt block goes in front of the frames it replaces, which are then deleted, one macro
    void NodemcFramesImportIsOneUndoStep()
    {
        StkFormat::NodemcClip clip;
        QStringList warnings;
        QString error;
        QVERIFY2(StkFormat::ImportNodemc(WriteMovieClip(TwoFrameArmClip()), QRectF(0, 0, W, H),
                                         &clip, &warnings, &error), qPrintable(error));
        Animation *animation = view->my_animation;
        view->MoveToFrame(animation->frame_list.last());
        const int frames_before = animation->frame_list.count();
        const int layers_before = CurrentFrame()->stick_figures.count();
        const QString name_before = CurrentFrame()->name;

        view->UpdateFrameOrder(animation->current_frame);
        const int start = animation->frame_list.indexOf(animation->current_frame);
        const int replaced = qMin(int(clip.frames.count()), int(animation->frame_list.count()) - start);
        QList<FrameData *> block;
        for (int k = 0; k < clip.frames.count(); k++) {
            FrameData *data = k < replaced ? ExtractFrameData(*animation->frame_list[start + k]) : new FrameData();
            for (StickFigureData *layer : clip.frames[k])
                AppendFigureToFrame(*data, layer->Clone());
            if (data->current_stick_figure == nullptr)
                data->current_stick_figure = data->stick_figures.first();
            block << data;
        }
        view->undo_stack->beginMacro("Import movie clip");
        view->InsertFrames(start, block);
        if (replaced > 0)
            view->DeleteFrames(start + clip.frames.count(), replaced);
        view->undo_stack->endMacro();
        view->MoveToFrame(animation->frame_list[start]);

        QCOMPARE(animation->frame_list.count(), frames_before + 1); // the current one was the last
        QCOMPARE(animation->frame_list[start]->stick_figures.count(), layers_before + 1);
        QCOMPARE(animation->frame_list[start]->name, name_before);
        QCOMPARE(animation->frame_list[start + 1]->stick_figures.count(), 1);
        QCOMPARE(animation->frame_list[start + 1]->stick_figures[0]->stick_list.count(), 3);

        view->undo_stack->undo(); // the whole macro: one step
        QCOMPARE(animation->frame_list.count(), frames_before);
        QCOMPARE(animation->frame_list[start]->stick_figures.count(), layers_before);
        view->MoveToFrame(animation->frame_list.last()); // later tests expect to stand on the last frame
    }

    // The render caches (StampAlongPath()'s tinted dab, the TEXT layout, the MULTILINE outline, the
    // composed masked VECTOR shape) are reused while their inputs are unchanged. Each check below
    // renders a stick, changes ONE input a cache keys on, renders the SAME view again and expects
    // the change on screen: a cache that ignored that input would show the old picture.
private:
    static QImage RenderPersistentScene(QGraphicsScene &render_scene, qreal zoom = 1.0)
    {
        QImage img(qRound(400 * zoom), qRound(400 * zoom), QImage::Format_ARGB32);
        img.fill(Qt::white);
        QPainter painter(&img);
        render_scene.render(&painter, QRectF(QPointF(0, 0), QSizeF(img.size())), QRectF(0, 0, 400, 400));
        return img;
    }
    static int CountPixels(const QImage &img, bool (*match)(QRgb))
    {
        int count = 0;
        for(int y = 0; y < img.height(); y++)
            for(int x = 0; x < img.width(); x++)
                if(match(img.pixel(x, y)))
                    count++;
        return count;
    }
    static bool Reddish(QRgb c) { return qRed(c) > 150 && qGreen(c) < 100 && qBlue(c) < 100; }
    static bool Bluish(QRgb c) { return qBlue(c) > 150 && qRed(c) < 100 && qGreen(c) < 100; }
private slots:

    // Heavy sticks at rest paint through Qt's item cache (StickGraphicsItem::SyncCacheMode()).
    // paint() also reads state many call sites change WITHOUT update() (the selection flag, the
    // depth, the handle size, the pen): the canvas must still look exactly as it does with the
    // cache off. Each step grabs the canvas twice with the cache (the first pass may restack),
    // then once with every stick's cache off, and compares.
    void ItemCacheCanvasMatchesTheUncachedOne()
    {
        struct Restore {
            MyView *v; int handles;
            ~Restore(){ handle_size = handles; v->resetTransform(); }
        } restore{view, handle_size};
        AddFrame();
        view->resize(800, 600);
        QList<StickData*> heavy;
        StickData *border = DrawStick(QPointF(100, 100), QPointF(300, 300));
        border->pen = QPen(QColor(200, 20, 20), 24);
        border->stroke_brush.stamp = MyView::MakeRoundBrush(64, 100, 100);
        heavy << border;
        StickData *multi = DrawStick(QPointF(200, 80), QPointF(200, 400));
        multi->stick_type = StickData::MULTILINE;
        multi->img_angle = -atan2(multi->my_line.dx(), multi->my_line.dy()) * 180 / M_PI;
        multi->polygon_points << QPointF(0.3, 0.5);
        multi->vertex_widths << 6 << 20 << 6;
        multi->pen = QPen(QColor(20, 20, 200), 6);
        heavy << multi;
        VectorShape mask = SquareShape(QPointF(-0.3, 0.2), 0.5, QBrush(Qt::black));
        VectorShape masked = SquareShape(QPointF(-0.5, 0.0), 1.0, QBrush(Qt::green));
        masked.mask = 0;
        heavy << AddVectorStick(QPointF(250, 150), QPointF(250, 350), { mask, masked });
        for(StickData *s : heavy){
            s->view->selected = false;
            s->view->Refresh(0);
            QCOMPARE(s->view->cacheMode(), QGraphicsItem::DeviceCoordinateCache);
        }
        auto compare = [&](const char *step){
            view->grab();
            const QImage cached = view->grab().toImage();
            for(StickData *s : heavy)
                s->view->setCacheMode(QGraphicsItem::NoCache);
            const QImage plain = view->grab().toImage();
            for(StickData *s : heavy)
                s->view->SyncCacheMode();
            QCOMPARE(cached.size(), plain.size());
            int different = 0;
            for(int y = 0; y < plain.height(); y++)
                for(int x = 0; x < plain.width(); x++){
                    const QRgb a = cached.pixel(x, y), b = plain.pixel(x, y);
                    if(qAbs(qRed(a) - qRed(b)) > 8 || qAbs(qGreen(a) - qGreen(b)) > 8 || qAbs(qBlue(a) - qBlue(b)) > 8)
                        different++;
                }
            QVERIFY2(different == 0, qPrintable(QStringLiteral("%1: %2 px differ from the uncached canvas")
                                                .arg(step).arg(different)));
            view->grab(); // refill the caches: the next edit must meet a cached picture of this state
        };
        view->grab();
        compare("at rest");
        border->view->selected = true;           // no update(), as the selection code does
        compare("selected without update");
        border->view->selected = false;
        compare("deselected without update");
        multi->z = border->z + 1;                // no Refresh(): paint() applies the depth
        compare("depth without update");
        handle_size = handle_size + 6;
        compare("handle size");
        border->pen.setColor(QColor(20, 160, 20)); // no Refresh()
        compare("pen colour without update");
        multi->vertex_widths[1] = 40;
        multi->view->Refresh(0);
        compare("vertex width with Refresh");
        heavy.last()->vector_shapes[1].brush = QBrush(Qt::magenta);
        compare("shape colour without update");
        view->scale(1.5, 1.5);
        compare("zoomed");
        view->rotate(20);
        compare("rotated");
        for(StickData *s : heavy)
            QCOMPARE(s->view->cacheMode(), QGraphicsItem::NoCache); // a turned view paints them plain
    }

    void BrushBorderDabCacheFollowsColourAndSize()
    {
        StickData d;
        d.stick_type = StickData::LINE;
        d.my_line = QLineF(200, 50, 200, 350);
        d.pen = QPen(QColor(220, 20, 20), 24);
        d.stroke_brush.stamp = MyView::MakeRoundBrush(64, 100, 100);
        QGraphicsScene render_scene; // declared after d: destroyed first, views before their data
        render_scene.setSceneRect(0, 0, 400, 400);
        StickGraphicsItem *item = new StickGraphicsItem(&d);
        render_scene.addItem(item);
        QVERIFY(CountPixels(RenderPersistentScene(render_scene), Reddish) > 100);

        d.pen = QPen(QColor(20, 20, 220), 24);
        const QImage blue = RenderPersistentScene(render_scene);
        QVERIFY2(CountPixels(blue, Bluish) > 100, "the border lost its new colour");
        QCOMPARE(CountPixels(blue, Reddish), 0); // not the cached red dab

        const int thin = CountPixels(blue, Bluish);
        d.pen.setWidthF(48);
        item->UpdateBr(0);
        QVERIFY2(CountPixels(RenderPersistentScene(render_scene), Bluish) > thin * 3 / 2,
                 "the border kept the cached small dab");
    }

    void TextLayoutCacheFollowsTextFontSpacingAndWidth()
    {
        if(QFontDatabase::families().isEmpty())
            QSKIP("no font installed: nothing to lay out");
        StickData d;
        d.stick_type = StickData::TEXT;
        d.my_line = QLineF(100, 50, 100, 350);
        d.img_angle = -atan2(d.my_line.dx(), d.my_line.dy()) * 180 / M_PI;
        d.text = "short";
        const QStringList families = QFontDatabase::families();
        d.text_font = QFont(families.contains("Arial") ? QStringLiteral("Arial") : families.first(), 10);
        QGraphicsScene render_scene;
        render_scene.setSceneRect(0, 0, 400, 400);
        StickGraphicsItem *item = new StickGraphicsItem(&d); // keeps its layout across the edits
        render_scene.addItem(item);
        // the reference: a brand-new view of a copy, which has nothing cached
        auto fresh_rect = [&d]{
            StickData copy;
            copy.CopyFrom(d);
            StickGraphicsItem fresh(&copy);
            return fresh.UpdateBr(0);
        };
        auto rect_text = [](const QRectF &r){
            return QStringLiteral("(%1,%2 %3x%4)").arg(r.x()).arg(r.y()).arg(r.width()).arg(r.height());
        };
        QRectF previous = fresh_rect();
        QCOMPARE(item->UpdateBr(0), previous);
        auto check = [&](const char *what){
            const QRectF expected = fresh_rect();
            const QRectF cached = item->UpdateBr(0);
            QVERIFY2(expected != previous, qPrintable(QStringLiteral("%1 does not move the text block, "
                     "so it proves nothing: %2").arg(what, rect_text(expected))));
            QVERIFY2(cached == expected, qPrintable(QStringLiteral("%1 kept the cached layout: %2, expected %3")
                     .arg(what, rect_text(cached), rect_text(expected))));
            previous = expected;
        };

        QString paragraph;
        for(int w = 0; w < 60; w++)
            paragraph += QStringLiteral("word%1 ").arg(w);
        d.text = paragraph;
        check("the text change");
        d.text_font.setPointSize(20);
        check("the font change");
        d.text_line_spacing = 3.0f;
        check("the spacing change");
        d.text_word_wrap = false;
        check("the wrap switch");
        d.text_word_wrap = true;
        check("the wrap switch back");
        // the layouts are also shared app-wide by content, so the fresh view above is no independent
        // reference for a change that moves the line rect anyway: a third of the wrap width must
        // at least double the extent across the lines (the line rect itself only shrinks)
        const QRectF wide = previous;
        d.my_line = QLineF(100, 50, 100, 150); // a third of the wrap width
        d.img_angle = -atan2(d.my_line.dx(), d.my_line.dy()) * 180 / M_PI;
        check("the wrap width change");
        QVERIFY2(qMax(previous.width(), previous.height()) > 2 * qMax(wide.width(), wide.height()),
                 qPrintable(QStringLiteral("the wrap width change kept the shared layout: %1 after %2")
                            .arg(rect_text(previous), rect_text(wide))));
    }

    void MultilineOutlineCacheFollowsVerticesAndWidths()
    {
        StickData d;
        d.stick_type = StickData::MULTILINE;
        d.my_line = QLineF(200, 50, 200, 350);
        d.img_angle = -atan2(d.my_line.dx(), d.my_line.dy()) * 180 / M_PI;
        d.pen = QPen(QColor(220, 20, 20), 4);
        d.polygon_points << QPointF(0.2, 0.5);
        d.vertex_widths << 4 << 4 << 4;
        QGraphicsScene render_scene;
        render_scene.setSceneRect(0, 0, 400, 400);
        StickGraphicsItem *item = new StickGraphicsItem(&d);
        render_scene.addItem(item);
        const QImage thin = RenderPersistentScene(render_scene);
        QVERIFY(CountPixels(thin, Reddish) > 100);

        d.vertex_widths[1] = 40;
        item->UpdateBr(0);
        const QImage wide = RenderPersistentScene(render_scene);
        QVERIFY2(CountPixels(wide, Reddish) > CountPixels(thin, Reddish) * 2,
                 "the width change kept the cached outline");

        d.polygon_points[0] = QPointF(-0.2, 0.5);
        item->UpdateBr(0);
        QVERIFY2(RenderPersistentScene(render_scene) != wide, "the vertex move kept the cached outline");
    }

    void MaskedVectorShapeCacheFollowsShapesAndZoom()
    {
        StickData v;
        v.stick_type = StickData::VECTOR;
        v.my_line = QLineF(100, 50, 100, 150); // pointing down: local (x, y) -> (100 + 100x, 50 + 100y)
        v.img_angle = 0;
        VectorShape mask = SquareShape(QPointF(-0.4, 0.1), 0.6, QBrush(Qt::black)); // scene 60..120
        VectorShape masked = SquareShape(QPointF(-0.5, 0.0), 1.0, QBrush(Qt::red)); // scene 50..150
        masked.mask = 0;
        v.vector_shapes << mask << masked;
        QGraphicsScene render_scene;
        render_scene.setSceneRect(0, 0, 400, 400);
        render_scene.addItem(new StickGraphicsItem(&v));
        const QPoint outside_mask(55, 55), inside_mask(90, 90);
        QImage img = RenderPersistentScene(render_scene);
        QCOMPARE(img.pixelColor(outside_mask), QColor(Qt::red));
        QCOMPARE(img.pixelColor(inside_mask), QColor(Qt::black)); // the hole shows the mask shape

        v.vector_shapes[1].brush = QBrush(Qt::green);
        img = RenderPersistentScene(render_scene);
        QVERIFY2(img.pixelColor(outside_mask) == QColor(Qt::green), "the colour change kept the cached image");

        v.vector_shapes[0].visible = false; // a hidden mask still masks: only the black fill goes
        img = RenderPersistentScene(render_scene);
        QCOMPARE(img.pixelColor(inside_mask), QColor(Qt::white));

        img = RenderPersistentScene(render_scene, 2.0); // another device transform
        QVERIFY2(img.pixelColor(outside_mask * 2) == QColor(Qt::green), "the zoom reused the 1x image");
        QCOMPARE(img.pixelColor(inside_mask * 2), QColor(Qt::white));
        QCOMPARE(img.pixelColor(QPoint(160, 260)), QColor(Qt::green)); // scene (80, 130): below the mask
    }

    // The view-only navigation tools (ROTATEVIEW/PANVIEW) and ResetView(), driven by real mouse
    // events: they move the VIEW and nothing else — the stick, the undo stack and the scene's own
    // rect (what icons and exports render) stay as they were. The pan runs zoomed out, where the
    // whole canvas fits the viewport: there QGraphicsView re-centres the scene by itself, which
    // swallows a pan unless UnlockViewNavigation() has made room for it.
    void ViewRotateAndPanLeaveTheDocumentUntouched()
    {
        struct Restore {
            MyView *v;
            ~Restore(){ v->ResetView(); v->SetTool(NOTOOL); }
        } restore{view};
        AddFrame();
        view->resize(800, 600);
        DrawStick(QPointF(400, 100), QPointF(400, 200));
        const QLineF line = CurrentStickFigure()->stick_list[0]->my_line;
        const int undo_count = view->undo_stack->count();
        const QRectF scene_rect = scene->sceneRect();
        QWidget *vp = view->viewport();
        // QTest::mouseMove() takes no modifiers, and Shift is the point of the snap
        auto move = [vp](QPoint pos, Qt::KeyboardModifiers mods){
            QMouseEvent ev(QEvent::MouseMove, pos, vp->mapToGlobal(pos), Qt::NoButton, Qt::LeftButton, mods);
            QCoreApplication::sendEvent(vp, &ev);
        };

        const QPointF probe(400, 200);
        view->ResetView();
        const QPoint home = view->mapFromScene(probe); // where the probe sits un-navigated

        // rotation and zoom pivot on the CANVAS centre, so first push the canvas off the screen
        // centre: a pivot on the viewport centre (the first cut) then visibly moves the canvas
        const QPointF canvas_centre = my_rect->sceneBoundingRect().center();
        auto pan_by = [&](QPoint d){
            view->SetTool(PANVIEW);
            const QPoint p = vp->rect().center();
            QTest::mousePress(vp, Qt::LeftButton, Qt::NoModifier, p);
            move(p + d, Qt::NoModifier);
            QTest::mouseRelease(vp, Qt::LeftButton, Qt::NoModifier, p + d);
        };
        pan_by(QPoint(120, 80));

        view->SetTool(ROTATEVIEW);
        // a click with no drag: makes the room (scroll bars may appear and shrink the viewport)
        // and turns nothing, so the pivot measured next is the one the drag turns about
        QTest::mouseClick(vp, Qt::LeftButton, Qt::NoModifier, vp->rect().center());
        QVERIFY(qAbs(view->ViewAngle()) < 1e-9);
        const QPoint c = view->mapFromScene(canvas_centre);
        QVERIFY2(QLineF(c, vp->rect().center()).length() > 50, "the canvas is not off-centre: nothing to tell apart");
        QTest::mousePress(vp, Qt::LeftButton, Qt::NoModifier, c + QPoint(200, 0));
        move(c + QPoint(141, 141), Qt::NoModifier);
        move(c + QPoint(0, 200), Qt::NoModifier);
        QVERIFY2(qAbs(view->ViewAngle() - 90) < 0.5, "the view did not turn with the cursor");
        QVERIFY2(QLineF(view->mapFromScene(canvas_centre), c).length() <= 2,
                 "the rotation did not pivot on the canvas centre");
        const QPoint at_110 = c + QPoint(-68, 188); // ~109.9° from where the drag started
        move(at_110, Qt::NoModifier);
        QVERIFY(qAbs(view->ViewAngle() - 109.9) < 0.5);
        move(at_110, Qt::ShiftModifier);
        QVERIFY2(qAbs(view->ViewAngle() - 105) < 1e-6, "Shift did not snap to a 15° step");
        QTest::mouseRelease(vp, Qt::LeftButton, Qt::NoModifier, at_110);

        view->ResetView();
        QVERIFY(view->transform().isIdentity());
        QCOMPARE(view->sceneRect(), scene->sceneRect()); // the room for panning is gone again
        QVERIFY(QLineF(view->mapFromScene(probe), home).length() <= 1);

        view->scale(0.1, 0.1); // the whole canvas fits: the case a pan used to do nothing in
        view->SetTool(PANVIEW);
        const QPoint p0 = vp->rect().center();
        QTest::mousePress(vp, Qt::LeftButton, Qt::NoModifier, p0);
        const QPoint before = view->mapFromScene(probe); // after the press: it makes the room
        move(p0 + QPoint(30, 20), Qt::NoModifier);
        move(p0 + QPoint(60, 40), Qt::NoModifier);
        QTest::mouseRelease(vp, Qt::LeftButton, Qt::NoModifier, p0 + QPoint(60, 40));
        QCOMPARE(view->mapFromScene(probe), before + QPoint(60, 40));
        view->ResetView(); // zoom AND pan
        QVERIFY(view->transform().isIdentity());
        QVERIFY(QLineF(view->mapFromScene(probe), home).length() <= 1);

        extern float zoom_lvl; // test_globals.cpp; the middle-drag zoom reads it
        // zoom: 200 px right doubles, back to the press restores, left/down shrinks; Shift
        // snaps the ABSOLUTE level to 10% steps. The canvas centre stays where it was on screen,
        // also through a burst of small moves (the first cut drifted ~half a pixel per event).
        pan_by(QPoint(-90, 60));
        view->SetTool(ZOOMVIEW);
        const QPoint z0 = vp->rect().center();
        QTest::mousePress(vp, Qt::LeftButton, Qt::NoModifier, z0);
        const QPoint pivot = view->mapFromScene(canvas_centre); // after the press: it makes the room
        QVERIFY(QLineF(pivot, vp->rect().center()).length() > 50);
        move(z0 + QPoint(200, 0), Qt::NoModifier);
        QVERIFY2(qAbs(view->ViewZoom() - 2) < 1e-6, "dragging right did not zoom in");
        QCOMPARE(zoom_lvl, 2.0f);
        QVERIFY2(QLineF(view->mapFromScene(canvas_centre), pivot).length() <= 2,
                 "the zoom did not pivot on the canvas centre");
        for(int i = 0; i < 60; i++)
            move(z0 + QPoint(i % 2 ? 7 : -5, 0), Qt::NoModifier);
        QVERIFY2(QLineF(view->mapFromScene(canvas_centre), pivot).length() <= 2,
                 "the canvas drifted over many small zoom steps");
        move(z0, Qt::NoModifier);
        QVERIFY(qAbs(view->ViewZoom() - 1) < 1e-6);
        move(z0 + QPoint(0, 200), Qt::NoModifier); // down = out
        QVERIFY2(qAbs(view->ViewZoom() - 0.5) < 1e-6, "dragging down did not zoom out");
        move(z0 + QPoint(-30, 0), Qt::NoModifier); // 2^-0.15 = 0.9013
        QVERIFY(qAbs(view->ViewZoom() - 0.9013) < 1e-3);
        move(z0 + QPoint(-30, 0), Qt::ShiftModifier);
        QVERIFY2(qAbs(view->ViewZoom() - 0.9) < 1e-9, "Shift did not snap to a 10% step");
        QTest::mouseRelease(vp, Qt::LeftButton, Qt::NoModifier, z0 + QPoint(-30, 0));
        view->ResetView();
        QCOMPARE(zoom_lvl, 1.0f);

        QCOMPARE(CurrentStickFigure()->stick_list[0]->my_line, line);
        QCOMPARE(view->undo_stack->count(), undo_count);
        QCOMPARE(scene->sceneRect(), scene_rect);
    }

    // The startup update check prompts only for a strictly newer release: numeric comparison
    // (0.10 > 0.9, which a string compare gets wrong), optional "v" prefix, trailing zeros
    // ignored, and a tag that is not a version never triggers the prompt.
    void UpdateCheckComparesReleaseTags()
    {
        QVERIFY(IsNewerRelease("v1.0.0", "0.9.0"));
        QVERIFY(IsNewerRelease("0.9.1", "0.9.0"));
        QVERIFY(IsNewerRelease("v0.10.0", "0.9.0"));
        QVERIFY(!IsNewerRelease("v0.9.0", "0.9.0"));
        QVERIFY(!IsNewerRelease("v0.9", "0.9.0"));
        QVERIFY(!IsNewerRelease("v0.8.5", "0.9.0"));
        QVERIFY(!IsNewerRelease("", "0.9.0"));
        QVERIFY(!IsNewerRelease("latest", "0.9.0"));
    }

    // A VECTOR stick (record v11) streams its shape layers: anchors with both handles, open and
    // closed shapes, name and visibility, and each shape's OWN paint — a texture fill and stroke,
    // a gradient, a border tip, the anchoring and tiling flags — through the stream, Clone(), and
    // an image table that writes a texture shared by fill and stroke once. A newer shape-list
    // format is refused rather than misread.
    void VectorStickRoundTrip()
    {
        QImage tile(4, 4, QImage::Format_ARGB32);
        tile.fill(qRgb(255, 0, 0));
        QImage tip(8, 8, QImage::Format_Alpha8);
        tip.fill(200);

        StickData source;
        source.stick_type = StickData::VECTOR;
        source.my_line = QLineF(10, 10, 10, 110);
        VectorShape open = SquareShape(QPointF(0, 0), 0.3, QBrush(tile), false);
        open.name = "open";
        open.visible = false;
        open.nodes[1].out_handle = QPointF(0.1, 0.2);
        open.nodes[2].in_handle = QPointF(-0.05, 0.01);
        open.nodes[2].smooth = true;
        open.pen = QPen(QBrush(tile), 3);
        open.texture_tiled = false;
        open.brush_follows_stick = false;
        open.stroke_brush.stamp = tip;
        open.stroke_brush.spacing = 40;
        open.stroke_brush.angle_jitter = 12;
        QLinearGradient gradient(0, 0, 1, 1);
        gradient.setCoordinateMode(QGradient::ObjectMode);
        gradient.setColorAt(0, Qt::blue);
        gradient.setColorAt(1, Qt::green);
        VectorShape closed = SquareShape(QPointF(0.2, 0.4), 0.5, QBrush(gradient));
        closed.name = "closed";
        closed.pen = QPen(Qt::black, 2.5);
        source.vector_shapes << open << closed;

        auto check = [&](const StickData &loaded) {
            QCOMPARE(loaded.stick_type, (qint32)StickData::VECTOR);
            QCOMPARE(loaded.vector_shapes.count(), 2);
            for (int i = 0; i < 2; i++) {
                const VectorShape &a = source.vector_shapes[i], &b = loaded.vector_shapes[i];
                QCOMPARE(b.name, a.name);
                QCOMPARE(b.visible, a.visible);
                QCOMPARE(b.closed, a.closed);
                QCOMPARE(b.brush_follows_stick, a.brush_follows_stick);
                QCOMPARE(b.texture_tiled, a.texture_tiled);
                QCOMPARE(b.pen.widthF(), a.pen.widthF());
                QCOMPARE(b.brush.style(), a.brush.style());
                QCOMPARE(b.nodes.count(), a.nodes.count());
                for (int j = 0; j < a.nodes.count(); j++) {
                    QCOMPARE(b.nodes[j].pos, a.nodes[j].pos);
                    QCOMPARE(b.nodes[j].in_handle, a.nodes[j].in_handle);
                    QCOMPARE(b.nodes[j].out_handle, a.nodes[j].out_handle);
                    QCOMPARE(b.nodes[j].smooth, a.nodes[j].smooth);
                }
            }
            const VectorShape &textured = loaded.vector_shapes[0];
            QCOMPARE(QColor(textured.brush.textureImage().pixel(1, 1)), QColor(Qt::red));
            QCOMPARE(QColor(textured.pen.brush().textureImage().pixel(1, 1)), QColor(Qt::red));
            QCOMPARE(textured.stroke_brush.stamp.size(), QSize(8, 8));
            QCOMPARE(textured.stroke_brush.spacing, 40);
            QCOMPARE(textured.stroke_brush.angle_jitter, 12);
            QVERIFY(loaded.vector_shapes[1].brush.gradient() != nullptr);
            QCOMPARE(loaded.vector_shapes[1].brush.gradient()->stops(), gradient.stops());
        };

        QByteArray bytes;
        {
            QDataStream out(&bytes, QIODevice::WriteOnly);
            out << source;
        }
        StickData loaded;
        {
            QDataStream in(&bytes, QIODevice::ReadOnly);
            in >> loaded;
            QCOMPARE(in.status(), QDataStream::Ok);
            QVERIFY(in.atEnd());
        }
        QCOMPARE(loaded.version, StickData::CURRENT_VERSION);
        check(loaded);

        StickData *clone = source.Clone();
        check(*clone);
        delete clone;

        // through a file's image table: the texture the fill and the stroke share is one entry
        ImageTable table;
        ImageTable *previous = InstallImageTable(&table);
        QByteArray indexed;
        {
            QDataStream out(&indexed, QIODevice::WriteOnly);
            out << source;
        }
        StickData from_table;
        {
            QDataStream in(&indexed, QIODevice::ReadOnly);
            in >> from_table;
            QCOMPARE(in.status(), QDataStream::Ok);
        }
        InstallImageTable(previous);
        int tile_entries = 0;
        for (const QImage &image : table.images)
            if (!image.isNull() && image.size() == tile.size() && QColor(image.pixel(1, 1)) == QColor(Qt::red))
                tile_entries++;
        QCOMPARE(tile_entries, 1);
        check(from_table);

        // the shape list's own format version (1), its count (2), then the first name's length
        // (8 bytes of UTF-16) and its first letter: a later format must be refused
        QByteArray header;
        {
            QDataStream out(&header, QIODevice::WriteOnly);
            out << StickData::VECTOR_SHAPES_VERSION << (qint32)2 << QString("open");
        }
        const int at = bytes.indexOf(header);
        QVERIFY(at > 0);
        QByteArray newer = bytes;
        newer[at + 3] = char(StickData::VECTOR_SHAPES_VERSION + 1);
        file_load_error.clear();
        StickData refused;
        {
            QDataStream in(&newer, QIODevice::ReadOnly);
            in >> refused;
            QCOMPARE(in.status(), QDataStream::ReadCorruptData);
        }
        QVERIFY(!file_load_error.isEmpty());
        QVERIFY(refused.vector_shapes.isEmpty());
        file_load_error.clear();
    }

    // The DRAWVECTOR tool end to end through real events: two clicks place the stick and enter
    // vector draw mode; a click is a corner, a click-and-drag a smooth anchor whose handles follow
    // the drag, a click on the first anchor closes the shape, a right click ends an open one.
    // One undo step per anchor (the drag adds none), an undo mid-session keeps the pen working,
    // and Enter, Esc, a double click and a tool switch all leave the mode.
    void DrawVectorViaRealMouseEvents()
    {
        AddFrame();
        view->resize(800, 600);
        auto at = [this](QPointF p) { return view->mapFromScene(p); };
        auto scene_of = [this, at](QPointF p) { return view->mapToScene(at(p)); }; // what a click really hits
        auto click = [this, at](QPointF p, Qt::MouseButton button = Qt::LeftButton) {
            QTest::mouseClick(view->viewport(), button, Qt::NoModifier, at(p));
        };
        auto near = [](QPointF a, QPointF b) { return QLineF(a, b).length() < 0.01; };

        view->SetTool(DRAWVECTOR);
        click(QPointF(100, 100));
        click(QPointF(100, 300));
        StickData *v = CurrentStickFigure()->stick_list.last();
        QCOMPARE(v->stick_type, (qint32)StickData::VECTOR);
        QCOMPARE(view->vector_tool, (int)MyView::VT_PEN);
        QVERIFY(v->vector_shapes.isEmpty());

        QSignalSpy pushes(view->undo_stack, &QUndoStack::indexChanged);
        click(QPointF(200, 100));
        QCOMPARE(v->vector_shapes.count(), 1);
        QCOMPARE(v->vector_shapes[0].nodes.count(), 1);
        QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(QPointF(300, 150)));
        QTest::mouseMove(view->viewport(), at(QPointF(320, 150)));
        QTest::mouseMove(view->viewport(), at(QPointF(340, 160)));
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(QPointF(340, 160)));
        const QTransform to_scene = v->PolygonTransform();
        const VectorNode smooth = v->vector_shapes[0].nodes[1];
        QVERIFY(smooth.smooth);
        const QPointF anchor = scene_of(QPointF(300, 150)), dragged = scene_of(QPointF(340, 160));
        QVERIFY(near(to_scene.map(smooth.pos), anchor));
        QVERIFY(near(to_scene.map(smooth.pos + smooth.out_handle), dragged));
        QVERIFY(near(to_scene.map(smooth.pos + smooth.in_handle), 2 * anchor - dragged)); // symmetric
        QVERIFY(v->vector_shapes[0].nodes[0].out_handle.isNull()); // the corner stays sharp
        click(QPointF(250, 250));
        click(QPointF(201, 101)); // on the first anchor: closes the shape
        QVERIFY(v->vector_shapes[0].closed);
        QCOMPARE(v->vector_shapes[0].nodes.count(), 3);
        QCOMPARE(pushes.count(), 4); // one step per anchor and for the close; the drag took none

        // a right click ends an open shape, and the next click starts another one on top
        click(QPointF(400, 100));
        click(QPointF(450, 120));
        click(QPointF(500, 100), Qt::RightButton);
        QCOMPARE(v->vector_shapes.count(), 2);
        QVERIFY(!v->vector_shapes[1].closed);
        QCOMPARE(v->vector_shapes[1].nodes.count(), 2);
        click(QPointF(400, 250));
        QCOMPARE(v->vector_shapes.count(), 3);

        // undo in the middle of the session takes that anchor (and its new shape) back; the frame
        // is rebuilt from the snapshot, and the pen keeps drawing on the rebuilt stick
        view->undo_stack->undo();
        v = CurrentStickFigure()->stick_list.last();
        QCOMPARE(v->vector_shapes.count(), 2);
        QCOMPARE(view->vector_tool, (int)MyView::VT_PEN);
        click(QPointF(420, 260));
        click(QPointF(470, 260));
        QCOMPARE(v->vector_shapes.count(), 3);
        QCOMPARE(v->vector_shapes[2].nodes.count(), 2);

        QTest::keyClick(view, Qt::Key_Return); // Enter leaves; the two-anchor shape stays
        QCOMPARE(view->vector_tool, (int)MyView::VT_NONE);
        QCOMPARE(v->vector_shapes.count(), 3);

        // the panel's pen re-enters; Esc leaves, dropping a lone anchor that draws nothing
        view->EnterVectorMode();
        QCOMPARE(view->vector_tool, (int)MyView::VT_PEN);
        click(QPointF(600, 400));
        QCOMPARE(v->vector_shapes.count(), 4);
        QTest::keyClick(view, Qt::Key_Escape);
        QCOMPARE(view->vector_tool, (int)MyView::VT_NONE);
        QCOMPARE(v->vector_shapes.count(), 3);
        QCOMPARE(CurrentStickFigure()->stick_list.last(), v); // Esc did not delete the stick

        view->EnterVectorMode();
        QTest::mouseDClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(QPointF(600, 450)));
        QCOMPARE(view->vector_tool, (int)MyView::VT_NONE);

        view->EnterVectorMode();
        view->SetTool(NOTOOL);
        QCOMPARE(view->vector_tool, (int)MyView::VT_NONE);
    }

    // The pen's first click on an existing shape: an end anchor of an open shape continues it (the
    // first anchor by reversing the shape), the outline of the selected shape gets a new anchor
    // (one undo step), and the outline of an unselected shape starts a new shape as before. The
    // Sharp/Curved toggle gives the selected anchors symmetric handles and takes them away again.
    void VectorPenContinuesAndSplitsShapes()
    {
        AddFrame();
        view->resize(800, 600);
        auto at = [this](QPointF p) { return view->mapFromScene(p); };
        auto click = [this, at](QPointF p, Qt::MouseButton button = Qt::LeftButton) {
            QTest::mouseClick(view->viewport(), button, Qt::NoModifier, at(p));
        };
        view->SetTool(DRAWVECTOR);
        click(QPointF(100, 100));
        click(QPointF(100, 300));
        StickData *v = CurrentStickFigure()->stick_list.last();
        QCOMPARE(v->stick_type, (qint32)StickData::VECTOR);
        click(QPointF(200, 100));
        click(QPointF(300, 100));
        click(QPointF(300, 200));
        click(QPointF(350, 250), Qt::RightButton);
        QCOMPARE(v->vector_shapes[0].nodes.count(), 3);

        click(QPointF(301, 201)); // the last anchor: drawing goes on from it
        QCOMPARE(v->vector_shapes.count(), 1);
        QCOMPARE(v->vector_shapes[0].nodes.count(), 3);
        click(QPointF(400, 200));
        QCOMPARE(v->vector_shapes.count(), 1);
        QCOMPARE(v->vector_shapes[0].nodes.count(), 4);
        click(QPointF(450, 250), Qt::RightButton);

        click(QPointF(199, 101)); // the first anchor: reversed, then appended to
        click(QPointF(200, 50));
        QCOMPARE(v->vector_shapes.count(), 1);
        const VectorShape &shape = v->vector_shapes[0];
        QCOMPARE(shape.nodes.count(), 5);
        const QTransform to_scene = v->PolygonTransform();
        auto scene_of_node = [&](int j) { return to_scene.map(v->vector_shapes[0].nodes[j].pos); };
        QVERIFY(QLineF(scene_of_node(0), view->mapToScene(at(QPointF(400, 200)))).length() < 0.01);
        QVERIFY(QLineF(scene_of_node(3), view->mapToScene(at(QPointF(200, 100)))).length() < 0.01);
        click(QPointF(250, 300), Qt::RightButton);

        // the outline of the current shape, halfway along the straight segment from (300,100) to (200,100)
        QSignalSpy pushes(view->undo_stack, &QUndoStack::indexChanged);
        click(QPointF(250, 100));
        QCOMPARE(pushes.count(), 1);
        v = CurrentStickFigure()->stick_list.last();
        QCOMPARE(v->vector_shapes.count(), 1);
        QCOMPARE(v->vector_shapes[0].nodes.count(), 6);
        const VectorNode inserted = v->vector_shapes[0].nodes[3];
        QVERIFY(QLineF(to_scene.map(inserted.pos), view->mapToScene(at(QPointF(250, 100)))).length() < 5);
        QVERIFY(qAbs(to_scene.map(inserted.pos).y() - view->mapToScene(at(QPointF(250, 100))).y()) < 0.01); // on the line
        QVERIFY(inserted.in_handle.isNull() && inserted.out_handle.isNull()); // a straight segment stays straight
        QVERIFY(v->view->selected_vector_nodes.contains(qMakePair(0, 3)));

        // Sharp/Curved on the inserted anchor: symmetric handles along its neighbours, then none
        QVERIFY(view->ToggleVectorNodeCurves());
        const VectorNode curved = v->vector_shapes[0].nodes[3];
        QVERIFY(curved.smooth);
        QVERIFY(!curved.out_handle.isNull());
        QVERIFY(QLineF(curved.in_handle, -curved.out_handle).length() < 1e-9);
        QVERIFY(view->ToggleVectorNodeCurves());
        QVERIFY(v->vector_shapes[0].nodes[3].in_handle.isNull() && v->vector_shapes[0].nodes[3].out_handle.isNull());
        QVERIFY(!v->vector_shapes[0].nodes[3].smooth);

        // a drag from the press that inserts an anchor (the straight segment (300,200)-(300,100))
        // moves the new anchor, in the insertion's undo step; one undo takes both back. The slots
        // share one undo stack: at MAXUNDO a push keeps the count, so count on an empty history.
        view->undo_stack->clear();
        QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(QPointF(300, 150)));
        QCOMPARE(v->vector_shapes[0].nodes.count(), 7);
        const QPointF placed = to_scene.map(v->vector_shapes[0].nodes[2].pos);
        QTest::mouseMove(view->viewport(), at(QPointF(320, 150)));
        QTest::mouseMove(view->viewport(), at(QPointF(340, 160)));
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(QPointF(340, 160)));
        QCOMPARE(view->undo_stack->count(), 1);
        const QPointF drag = view->mapToScene(at(QPointF(340, 160))) - view->mapToScene(at(QPointF(300, 150)));
        QVERIFY(QLineF(to_scene.map(v->vector_shapes[0].nodes[2].pos), placed + drag).length() < 0.01);
        view->undo_stack->undo();
        v = CurrentStickFigure()->stick_list.last();
        QCOMPARE(v->vector_shapes[0].nodes.count(), 6);

        // with no shape selected, the same outline is just where a new shape starts
        view->my_animation->vector_shape_row = -1;
        v->view->selected_vector_nodes.clear();
        click(QPointF(350, 200));
        QCOMPARE(v->vector_shapes.count(), 2);
        QCOMPARE(v->vector_shapes[0].nodes.count(), 6);
        QTest::keyClick(view, Qt::Key_Escape);
        QCOMPARE(v->vector_shapes.count(), 1);
    }

    // The panel's Flip H / Flip V mirror the shapes on screen about their box centre, handles
    // included, as one undo step each; flipping twice is the identity.
    void FlipVectorShapesMirrorsOnScreen()
    {
        AddFrame();
        view->resize(800, 600);
        auto click = [this](QPointF p, Qt::MouseButton button = Qt::LeftButton) {
            QTest::mouseClick(view->viewport(), button, Qt::NoModifier, view->mapFromScene(p));
        };
        view->SetTool(DRAWVECTOR);
        click(QPointF(100, 100));
        click(QPointF(130, 260)); // a slanted stick: the flip is the screen's, not the stick's
        StickData *v = CurrentStickFigure()->stick_list.last();
        click(QPointF(200, 100));
        click(QPointF(300, 100));
        click(QPointF(300, 200));
        click(QPointF(350, 250), Qt::RightButton);
        QTest::keyClick(view, Qt::Key_Escape);
        QCOMPARE(v->vector_shapes.count(), 1);
        v->vector_shapes[0].nodes[1].out_handle = QPointF(0.1, 0.05); // a handle must mirror too
        const QTransform to_scene = v->PolygonTransform();
        const VectorShape before = v->vector_shapes[0];
        const QRectF box = VectorPath(before, to_scene).boundingRect();

        // the slots share one undo stack: at MAXUNDO a push drops the oldest entry and the count
        // stays, so measure "one undo step" on an empty history
        view->undo_stack->clear();
        const int steps = view->undo_stack->count();
        QVERIFY(view->FlipVectorShapes({0}, true));
        QCOMPARE(view->undo_stack->count(), steps + 1);
        for(int j = 0; j < before.nodes.count(); j++){
            const VectorNode &a = before.nodes[j], &b = v->vector_shapes[0].nodes[j];
            const QPointF pa = to_scene.map(a.pos), pb = to_scene.map(b.pos);
            QVERIFY(qAbs(pb.x() - (2 * box.center().x() - pa.x())) < 1e-6);
            QVERIFY(qAbs(pb.y() - pa.y()) < 1e-6);
            const QPointF ha = to_scene.map(a.pos + a.out_handle) - pa, hb = to_scene.map(b.pos + b.out_handle) - pb;
            QVERIFY(QLineF(hb, QPointF(-ha.x(), ha.y())).length() < 1e-6);
        }
        QVERIFY(view->FlipVectorShapes({0}, false));
        QVERIFY(view->FlipVectorShapes({0}, false));
        QVERIFY(view->FlipVectorShapes({0}, true));
        for(int j = 0; j < before.nodes.count(); j++)
            QVERIFY(QLineF(to_scene.map(v->vector_shapes[0].nodes[j].pos), to_scene.map(before.nodes[j].pos)).length() < 1e-6);
        QVERIFY(!view->FlipVectorShapes({}, true));
        QVERIFY(!view->FlipVectorShapes({5}, true));
    }

    // Rectangle select is the lasso with a box trace: a drag selects the anchors inside the box,
    // Shift adds to the selection, and a plain click empties it.
    void VectorRectSelectPicksAnchorsInTheBox()
    {
        AddFrame();
        view->resize(800, 600);
        auto at = [this](QPointF p) { return view->mapFromScene(p); };
        auto click = [this, at](QPointF p, Qt::MouseButton button = Qt::LeftButton) {
            QTest::mouseClick(view->viewport(), button, Qt::NoModifier, at(p));
        };
        auto drag = [this, at](QPointF from, QPointF to, Qt::KeyboardModifiers mods = Qt::NoModifier) {
            QTest::mousePress(view->viewport(), Qt::LeftButton, mods, at(from));
            QMouseEvent move(QEvent::MouseMove, at(to), view->viewport()->mapToGlobal(at(to)),
                             Qt::NoButton, Qt::LeftButton, mods);
            QApplication::sendEvent(view->viewport(), &move);
            QTest::mouseRelease(view->viewport(), Qt::LeftButton, mods, at(to));
        };
        view->SetTool(DRAWVECTOR);
        click(QPointF(100, 100));
        click(QPointF(100, 300));
        StickData *v = CurrentStickFigure()->stick_list.last();
        click(QPointF(200, 100));
        click(QPointF(300, 100));
        click(QPointF(300, 200));
        click(QPointF(350, 250), Qt::RightButton);
        QTest::keyClick(view, Qt::Key_Escape);
        QCOMPARE(v->vector_shapes[0].nodes.count(), 3);

        view->SetVectorTool(MyView::VT_RECT_SELECT);
        QCOMPARE(view->vector_tool, (int)MyView::VT_RECT_SELECT);
        QSet<QPair<int,int>> &selection = v->view->selected_vector_nodes;
        drag(QPointF(180, 80), QPointF(320, 120)); // the two top anchors
        QCOMPARE(selection, (QSet<QPair<int,int>>{ {0, 0}, {0, 1} }));
        drag(QPointF(320, 220), QPointF(280, 180), Qt::ShiftModifier); // dragged backwards, Shift adds
        QCOMPARE(selection.size(), 3);
        drag(QPointF(320, 220), QPointF(280, 180)); // without Shift it replaces
        QCOMPARE(selection, (QSet<QPair<int,int>>{ {0, 2} }));
        click(QPointF(500, 500));
        QVERIFY(selection.isEmpty());
        view->SetVectorTool(MyView::VT_NONE);
    }

    // The vector magnet moves the current shape's anchors around the press along the drag, less the
    // farther they lay: the anchor under the press follows the cursor, a farther one by the drag
    // times (1 - (d/R)^2)^2 however the drag wandered (its moves never compound), one out of reach
    // not at all; the drag is one undo step. Held still, or with nothing in reach, it changes nothing
    // and takes no step (the old magnet kept pulling toward the cursor until the anchors collapsed
    // into it). Esc leaves the tool like every vector tool.
    void VectorMagnetDragsTheCurrentShapesAnchorsWithFalloff()
    {
        AddFrame();
        view->resize(800, 600);
        struct Restore { MyView *v; int strength, radius;
                         ~Restore(){ v->vector_magnet_strength = strength; v->vector_magnet_radius = radius; } }
            restore{view, view->vector_magnet_strength, view->vector_magnet_radius};
        auto at = [this](QPointF p) { return view->mapFromScene(p); };
        auto click = [this, at](QPointF p, Qt::MouseButton button = Qt::LeftButton) {
            QTest::mouseClick(view->viewport(), button, Qt::NoModifier, at(p));
        };
        // press at from, one move (left button held) to each of moves, release at the last
        auto drag = [this, at](QPointF from, const QList<QPointF> &moves) {
            QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(from));
            for(const QPointF &to : moves){
                QMouseEvent move(QEvent::MouseMove, at(to), view->viewport()->mapToGlobal(at(to)),
                                 Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
                QApplication::sendEvent(view->viewport(), &move);
            }
            QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(moves.last()));
        };
        view->SetTool(DRAWVECTOR);
        click(QPointF(100, 100));
        click(QPointF(100, 300));
        StickData *v = CurrentStickFigure()->stick_list.last();
        click(QPointF(200, 100));
        click(QPointF(300, 100));
        click(QPointF(300, 200));
        click(QPointF(350, 250), Qt::RightButton);
        QTest::keyClick(view, Qt::Key_Escape);
        QCOMPARE(v->vector_shapes[0].nodes.count(), 3);
        // v is re-read after an undo, which rebuilds the sticks
        auto anchors = [&v]() {
            QList<QPointF> a;
            for(const VectorNode &node : v->vector_shapes[0].nodes)
                a << v->PolygonTransform().map(node.pos);
            return a;
        };

        view->SetVectorTool(MyView::VT_MAGNET);
        QCOMPARE(view->vector_tool, (int)MyView::VT_MAGNET);
        view->vector_magnet_radius = 130; // anchor 1 is 100 px from anchor 0, anchor 2 about 141
        view->vector_magnet_strength = 100;
        const QList<QPointF> before = anchors();
        const int steps = view->undo_stack->count();
        const QPointF press(200, 100), to(230, 120); // on anchor 0
        drag(press, {QPointF(210, 140), QPointF(250, 90), QPointF(205, 105), to}); // wanders, ends at to
        // the press and the drag as the view sees them (the mouse lands on whole viewport pixels)
        const QPointF press_scene = view->mapToScene(at(press));
        const QPointF dragged = view->mapToScene(at(to)) - press_scene;
        const qreal reach = QLineF(view->mapToScene(QPoint(0, 0)), view->mapToScene(QPoint(130, 0))).length();
        const qreal u = QLineF(before[1], press_scene).length() / reach;
        const QList<QPointF> after = anchors();
        QVERIFY2(QLineF(after[0], before[0] + dragged).length() < 0.05, "the anchor under the press did not follow the drag");
        QVERIFY2(u < 1 && QLineF(after[1], before[1] + dragged * ((1 - u*u) * (1 - u*u))).length() < 1e-6,
                 "the farther anchor did not follow its share of the whole drag");
        QVERIFY2(QLineF(after[2], before[2]).length() < 1e-6, "an anchor out of reach moved");
        QCOMPARE(view->undo_stack->count(), steps + 1);

        drag(QPointF(300, 200), {QPointF(300, 200), QPointF(300, 200), QPointF(300, 200)}); // held still
        QCOMPARE(anchors(), after);
        view->vector_magnet_radius = 5; // nothing in reach
        drag(QPointF(500, 400), {QPointF(520, 400)});
        QCOMPARE(anchors(), after);
        QCOMPARE(view->undo_stack->count(), steps + 1);
        view->Undo();
        v = CurrentStickFigure()->stick_list.last();
        QCOMPARE(anchors(), before);

        QTest::keyClick(view, Qt::Key_Escape);
        QCOMPARE(view->vector_tool, (int)MyView::VT_NONE);
        view->SetTool(NOTOOL);
    }

    // The vector smudge moves the current shape's anchors under the brush along the drag: with a hard
    // brush at 100% opacity an anchor under it follows the cursor exactly, one out of reach stays, and
    // the drag is one undo step. Opacity 0 moves nothing and takes no step.
    void VectorSmudgeDragsAnchorsUnderTheBrush()
    {
        AddFrame();
        view->resize(800, 600);
        struct Restore { MyView *v; int size, opacity, hardness;
                         ~Restore(){ v->draw_brush_size = size; v->draw_brush_opacity = opacity; v->draw_brush_hardness = hardness; } }
            restore{view, view->draw_brush_size, view->draw_brush_opacity, view->draw_brush_hardness};
        auto at = [this](QPointF p) { return view->mapFromScene(p); };
        auto click = [this, at](QPointF p, Qt::MouseButton button = Qt::LeftButton) {
            QTest::mouseClick(view->viewport(), button, Qt::NoModifier, at(p));
        };
        auto drag = [this, at](QPointF from, QPointF to) {
            QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(from));
            QMouseEvent move(QEvent::MouseMove, at(to), view->viewport()->mapToGlobal(at(to)),
                             Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(view->viewport(), &move);
            QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(to));
        };
        view->SetTool(DRAWVECTOR);
        click(QPointF(100, 100));
        click(QPointF(100, 300));
        StickData *v = CurrentStickFigure()->stick_list.last();
        click(QPointF(200, 100));
        click(QPointF(300, 100));
        click(QPointF(300, 200));
        click(QPointF(350, 250), Qt::RightButton);
        QTest::keyClick(view, Qt::Key_Escape);
        QCOMPARE(v->vector_shapes[0].nodes.count(), 3);
        auto anchor = [&v](int j) { return v->PolygonTransform().map(v->vector_shapes[0].nodes[j].pos); };

        view->SetVectorTool(MyView::VT_SMUDGE);
        QCOMPARE(view->vector_tool, (int)MyView::VT_SMUDGE);
        view->draw_brush_size = 100;    // 50 screen px of reach
        view->draw_brush_hardness = 100; // full weight almost to the rim
        view->draw_brush_opacity = 0;
        const int steps = view->undo_stack->count();
        const QPointF a0 = anchor(0), a1 = anchor(1);
        drag(QPointF(300, 110), QPointF(330, 110));
        QCOMPARE(anchor(1), a1);
        QCOMPARE(view->undo_stack->count(), steps);

        view->draw_brush_opacity = 100;
        drag(QPointF(300, 110), QPointF(330, 110));
        // the drag as the view sees it (the mouse lands on whole viewport pixels)
        const QPointF dragged = view->mapToScene(at(QPointF(330, 110))) - view->mapToScene(at(QPointF(300, 110)));
        QVERIFY2(QLineF(anchor(1), a1 + dragged).length() < 1e-6, "the anchor under the brush did not follow the drag");
        QVERIFY2(QLineF(anchor(0), a0).length() < 1e-6, "an anchor out of reach moved");
        QCOMPARE(view->undo_stack->count(), steps + 1);

        QTest::keyClick(view, Qt::Key_Escape);
        QCOMPARE(view->vector_tool, (int)MyView::VT_NONE);
        view->SetTool(NOTOOL);
    }

    // Each shape is painted with its own paint, in list order (the last on top), and hidden ones
    // not at all; the skeleton only shows while nothing is visible. Tiling is per shape: a
    // non-tiling texture on one shape is clipped to its single tile while the other one tiles.
    void VectorShapesRenderPerShapePaintInLayerOrder()
    {
        StickData v;
        v.stick_type = StickData::VECTOR;
        v.my_line = QLineF(100, 50, 100, 150); // pointing down: local (x, y) -> (100 + 100x, 50 + 100y)
        v.img_angle = 0;
        v.pen = QPen(Qt::black, 4);
        auto render = [](StickData *data) {
            QGraphicsScene render_scene;
            render_scene.setSceneRect(0, 0, 200, 200);
            render_scene.addItem(new StickGraphicsItem(data)); // the scene owns the view
            QImage img(200, 200, QImage::Format_ARGB32);
            img.fill(Qt::white);
            QPainter painter(&img);
            render_scene.render(&painter, QRectF(0, 0, 200, 200), QRectF(0, 0, 200, 200));
            painter.end();
            return img;
        };
        const QPoint overlap(105, 105), only_red(65, 65), only_blue(140, 140), skeleton(100, 80);

        QCOMPARE(render(&v).pixelColor(skeleton), QColor(Qt::black)); // nothing yet: the spine shows

        v.vector_shapes << SquareShape(QPointF(-0.4, 0.1), 0.6, QBrush(Qt::red))   // scene 60..120
                        << SquareShape(QPointF(-0.1, 0.4), 0.6, QBrush(Qt::blue)); // scene 90..150
        QImage img = render(&v);
        QCOMPARE(img.pixelColor(overlap), QColor(Qt::blue)); // the later shape is on top
        QCOMPARE(img.pixelColor(only_red), QColor(Qt::red));
        QCOMPARE(img.pixelColor(only_blue), QColor(Qt::blue));
        QCOMPARE(img.pixelColor(QPoint(100, 55)), QColor(Qt::white)); // shapes visible: no spine

        v.vector_shapes.move(1, 0);
        QCOMPARE(render(&v).pixelColor(overlap), QColor(Qt::red));
        v.vector_shapes[1].visible = false; // the red one, now on top
        img = render(&v);
        QCOMPARE(img.pixelColor(overlap), QColor(Qt::blue));
        QCOMPARE(img.pixelColor(only_red), QColor(Qt::white));

        // tiling: a 10 px green tile placed at the stick's origin (scene 100..110 x 50..60)
        QImage tile(10, 10, QImage::Format_ARGB32);
        tile.fill(Qt::green);
        v.vector_shapes[1].visible = true;
        v.vector_shapes[0].brush = QBrush(tile); // blue square, 90..150
        v.vector_shapes[1].brush = QBrush(tile); // red square, 60..120, tiling
        v.vector_shapes[0].texture_tiled = false;
        img = render(&v);
        QCOMPARE(img.pixelColor(only_blue), QColor(Qt::white)); // its one instance is elsewhere
        QCOMPARE(img.pixelColor(only_red), QColor(Qt::green));  // the other shape still tiles
        v.vector_shapes[0].texture_tiled = true;
        QCOMPARE(render(&v).pixelColor(only_blue), QColor(Qt::green));
    }

    // A VECTOR stick's shapes can each have a depth of their own (vector_depth_enabled, off by
    // default): a raised shape shows in front of ANOTHER stick, a lowered one behind it, shapes
    // sharing a depth keep the layer order, and with the switch off the offsets are ignored. The
    // offsets and the switch survive the stream and Clone(), the bucket's hit test follows the
    // drawing order, and on the live canvas the three panel actions are one undo step each and
    // keep one helper item per depth in the scene.
    void VectorShapeDepthInterleavesWithOtherSticks()
    {
        StickData v;
        v.stick_type = StickData::VECTOR;
        v.my_line = QLineF(100, 50, 100, 150); // pointing down: local (x, y) -> (100 + 100x, 50 + 100y)
        v.img_angle = 0;
        v.vector_shapes << SquareShape(QPointF(-0.4, 0.1), 0.6, QBrush(Qt::red))   // scene 60..120
                        << SquareShape(QPointF(-0.1, 0.4), 0.6, QBrush(Qt::blue)); // scene 90..150
        StickData cover; // another stick, one depth unit above, hiding all of the first
        cover.stick_type = StickData::VECTOR;
        cover.my_line = v.my_line;
        cover.img_angle = 0;
        cover.z = 1;
        cover.vector_shapes << SquareShape(QPointF(-0.5, 0), 1.0, QBrush(Qt::green)); // scene 50..150
        auto render = [](const QList<StickData*> &sticks) {
            QGraphicsScene render_scene;
            render_scene.setSceneRect(0, 0, 200, 200);
            for (StickData *data : sticks)
                render_scene.addItem(new StickGraphicsItem(data)); // the scene owns the views
            QImage img(200, 200, QImage::Format_ARGB32);
            img.fill(Qt::white);
            QPainter painter(&img);
            render_scene.render(&painter, QRectF(0, 0, 200, 200), QRectF(0, 0, 200, 200));
            painter.end();
            return img;
        };
        const QPoint overlap(105, 105), only_red(65, 65), only_blue(140, 140);

        // the depth decides in a one-shot render scene too, whatever order the views were added in
        QCOMPARE(render({ &v, &cover }).pixelColor(overlap), QColor(Qt::green));
        QCOMPARE(render({ &cover, &v }).pixelColor(overlap), QColor(Qt::green));

        v.vector_shapes[0].depth_offset = 2; // the red one, to depth 2: above the cover
        QCOMPARE(render({ &v, &cover }).pixelColor(only_red), QColor(Qt::green)); // switch off: ignored
        QCOMPARE(ShapeAt(v, QPointF(105, 105), 1), 1);
        v.vector_depth_enabled = true;
        QImage img = render({ &v, &cover });
        QCOMPARE(img.pixelColor(only_red), QColor(Qt::red));
        QCOMPARE(img.pixelColor(overlap), QColor(Qt::red));    // red over the cover over blue
        QCOMPARE(img.pixelColor(only_blue), QColor(Qt::green)); // blue stayed in the stick's plane
        QCOMPARE(ShapeAt(v, QPointF(105, 105), 1), 0);          // the bucket hits what is on top
        QCOMPARE(v.VectorShapeDepth(0), 2.0);
        QCOMPARE(v.VectorShapeDepth(1), 0.0);

        v.vector_shapes[1].depth_offset = 2; // the same depth: the layer order decides again
        img = render({ &v, &cover });
        QCOMPARE(img.pixelColor(overlap), QColor(Qt::blue));
        QCOMPARE(img.pixelColor(only_red), QColor(Qt::red));

        v.z = 1.5; // the stick above the cover, one shape sent below it
        v.vector_shapes[0].depth_offset = 0;
        v.vector_shapes[1].depth_offset = -1;
        img = render({ &v, &cover });
        QCOMPARE(img.pixelColor(only_red), QColor(Qt::red));
        QCOMPARE(img.pixelColor(only_blue), QColor(Qt::green));
        QCOMPARE(img.pixelColor(overlap), QColor(Qt::red));

        // the switch and the offsets survive the stream and Clone()
        QByteArray bytes;
        {
            QDataStream out(&bytes, QIODevice::WriteOnly);
            out << v;
        }
        StickData loaded;
        {
            QDataStream in(&bytes, QIODevice::ReadOnly);
            in >> loaded;
            QCOMPARE(in.status(), QDataStream::Ok);
            QVERIFY(in.atEnd());
        }
        StickData *clone = v.Clone();
        for (const StickData *copy : { static_cast<const StickData*>(&loaded), static_cast<const StickData*>(clone) }) {
            QVERIFY(copy->vector_depth_enabled);
            QCOMPARE(copy->vector_shapes[0].depth_offset, 0.0);
            QCOMPARE(copy->vector_shapes[1].depth_offset, -1.0);
        }
        delete clone;

        // live canvas: the panel's three actions (MyView::SetVectorDepthEnabled() and friends)
        AddFrame();
        StickData *a = AddVectorStick(QPointF(200, 100), QPointF(200, 200),
                                      { SquareShape(QPointF(-0.5, 0), 1.0, QBrush(Qt::gray)),
                                        SquareShape(QPointF(0, 0.5), 0.3, QBrush(Qt::darkGray)) });
        QSignalSpy steps(view->undo_stack, &QUndoStack::indexChanged);
        view->SetVectorShapeDepth({ 0 }, 5.0);
        QCOMPARE(a->vector_shapes[0].depth_offset, 5.0 - a->z);
        QVERIFY(a->view->shape_layers.isEmpty()); // stored, but the switch is off: no layer
        view->SetVectorDepthEnabled(true);
        QCOMPARE(steps.count(), 2);
        QCOMPARE(a->view->shape_layers.count(), 1);
        QCOMPARE(a->view->shape_layers[0]->scene(), a->view->scene());
        QCOMPARE(a->view->shape_layers[0]->zValue(), 5.0);
        view->SetVectorShapeDepth({ 0 }, a->z); // the stick's own depth: back in its plane
        QCOMPARE(a->vector_shapes[0].depth_offset, 0.0);
        QVERIFY(a->view->shape_layers.isEmpty());
        view->ResetVectorShapeDepths();
        QCOMPARE(steps.count(), 3); // nothing to reset: no step
        view->SetVectorShapeDepth({ 0, 1 }, 7.0);
        QCOMPARE(a->view->shape_layers.count(), 1); // one layer for the two shapes at one depth
        view->ResetVectorShapeDepths();
        QCOMPARE(steps.count(), 5);
        QVERIFY(a->view->shape_layers.isEmpty());
        QVERIFY(a->vector_depth_enabled); // reset restores the order, it does not switch the option off

        view->undo_stack->undo(); // the reset: both shapes back on their layer, in the scene
        a = view->VectorStick();
        QVERIFY(a != nullptr);
        QCOMPARE(a->vector_shapes[1].depth_offset, 7.0 - a->z);
        QCOMPARE(a->view->shape_layers.count(), 1);
        QCOMPARE(a->view->shape_layers[0]->scene(), a->view->scene());
        const int items_with_layer = scene->items().count();
        view->SetVectorDepthEnabled(false);
        QVERIFY(view->VectorStick()->view->shape_layers.isEmpty());
        QCOMPARE(scene->items().count(), items_with_layer - 1); // the layer left the scene with it
    }

    // Ctrl+drag on an anchor moves it (one undo step, none for a plain click), Ctrl+drag on a
    // smooth anchor's handle keeps the opposite handle on its line at its own length (Alt breaks
    // it), the lasso selects the anchors inside it, Delete removes them as one step (a shape left
    // with fewer than two goes too), and the selection lapses when another stick is selected.
    void VectorNodeEditingLassoAndDelete()
    {
        AddFrame();
        view->resize(800, 600);
        view->SetTool(NOTOOL);
        auto at = [this](QPointF p) { return view->mapFromScene(p); };
        auto scene_of = [this, at](QPointF p) { return view->mapToScene(at(p)); };
        // a 100 px stick pointing down from (300, 100): local (x, y) -> (300 + 100x, 100 + 100y)
        VectorShape square = SquareShape(QPointF(0, 0), 1.0, QBrush(Qt::gray));
        VectorShape small = SquareShape(QPointF(1.5, 0), 0.5, QBrush(Qt::gray));
        StickData *v = AddVectorStick(QPointF(300, 100), QPointF(300, 200), { square, small });
        QCOMPARE(view->VectorStick(), v);
        auto node_scene = [&](int shape, int node) {
            return v->PolygonTransform().map(v->vector_shapes[shape].nodes[node].pos);
        };
        auto near = [](QPointF a, QPointF b, qreal tol = 0.01) { return QLineF(a, b).length() < tol; };

        // Ctrl+click on the anchor at (400, 100) selects it and takes no step...
        QSignalSpy pushes(view->undo_stack, &QUndoStack::indexChanged);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::ControlModifier, at(QPointF(400, 100)));
        QCOMPARE(v->view->selected_vector_nodes, (QSet<QPair<int,int>>{ qMakePair(0, 1) }));
        QCOMPARE(pushes.count(), 0);
        // Ctrl+Shift adds (300, 100) and keeps a selected anchor selected; Ctrl+Alt takes (400, 100)
        // out and leaves the rest; a Ctrl+Alt miss keeps the selection
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::ControlModifier | Qt::ShiftModifier, at(QPointF(300, 100)));
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::ControlModifier | Qt::ShiftModifier, at(QPointF(400, 100)));
        QCOMPARE(v->view->selected_vector_nodes, (QSet<QPair<int,int>>{ qMakePair(0, 0), qMakePair(0, 1) }));
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::ControlModifier | Qt::AltModifier, at(QPointF(400, 100)));
        QCOMPARE(v->view->selected_vector_nodes, (QSet<QPair<int,int>>{ qMakePair(0, 0) }));
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::ControlModifier | Qt::AltModifier, at(QPointF(350, 150)));
        QCOMPARE(v->view->selected_vector_nodes, (QSet<QPair<int,int>>{ qMakePair(0, 0) }));
        QCOMPARE(pushes.count(), 0);
        QCOMPARE(v->my_line, QLineF(300, 100, 300, 200));
        // ...and a Ctrl+drag moves it by the drag, as one step
        const QPointF start = node_scene(0, 1);
        QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::ControlModifier, at(QPointF(400, 100)));
        QTest::mouseMove(view->viewport(), at(QPointF(420, 110)));
        QTest::mouseMove(view->viewport(), at(QPointF(430, 120)));
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::ControlModifier, at(QPointF(430, 120)));
        const QPointF moved_to = start + scene_of(QPointF(430, 120)) - scene_of(QPointF(400, 100));
        QVERIFY2(near(node_scene(0, 1), moved_to),
                 qPrintable(QString("anchor at %1,%2 instead of %3,%4 (view scale %5)").arg(node_scene(0, 1).x()).arg(node_scene(0, 1).y())
                            .arg(moved_to.x()).arg(moved_to.y()).arg(view->transform().m11())));
        QCOMPARE(pushes.count(), 1);
        QCOMPARE(CurrentFrame()->CurrentStick(), v); // a node edit, not a stick rotation
        QCOMPARE(v->my_line, QLineF(300, 100, 300, 200));

        // a smooth anchor: dragging its out handle swings the in handle to the opposite side
        VectorNode &corner = v->vector_shapes[0].nodes[2]; // at (400, 200)
        corner.smooth = true;
        corner.out_handle = QPointF(0.2, 0);
        corner.in_handle = QPointF(-0.1, 0);
        v->view->selected_vector_nodes = { qMakePair(0, 2) };
        v->view->Refresh(0);
        const QPointF tip = v->PolygonTransform().map(corner.pos + corner.out_handle); // (420, 200)
        QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::ControlModifier, at(tip));
        QTest::mouseMove(view->viewport(), at(tip + QPointF(0, 15)));
        QTest::mouseMove(view->viewport(), at(QPointF(400, 230)));
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::ControlModifier, at(QPointF(400, 230)));
        const VectorNode &bent = v->vector_shapes[0].nodes[2];
        const QPointF out_dir = bent.out_handle / QLineF(QPointF(), bent.out_handle).length();
        const QPointF in_dir = bent.in_handle / QLineF(QPointF(), bent.in_handle).length();
        QVERIFY(near(out_dir, -in_dir, 1e-6));                          // collinear, opposite
        QVERIFY(qAbs(QLineF(QPointF(), bent.in_handle).length() - 0.1) < 1e-6); // its own length
        QVERIFY(bent.smooth);
        QCOMPARE(pushes.count(), 2);

        // the lasso: around the two left anchors of the big square (x = 300)
        view->SetVectorTool(MyView::VT_LASSO);
        QCOMPARE(view->vector_tool, (int)MyView::VT_LASSO);
        const QList<QPointF> loop = { QPointF(280, 80), QPointF(330, 80), QPointF(330, 230), QPointF(280, 230), QPointF(280, 81) };
        QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(loop[0]));
        for (int i = 1; i < loop.count(); i++)
            QTest::mouseMove(view->viewport(), at(loop[i]));
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(loop.last()));
        QCOMPARE(v->view->selected_vector_nodes, (QSet<QPair<int,int>>{ qMakePair(0, 0), qMakePair(0, 3) }));
        QCOMPARE(v->my_line, QLineF(300, 100, 300, 200)); // the lasso took the press, not the tool
        // plus the three anchors of the small square with Shift: two lassos, one selection
        view->LassoSelectVectorNodes(QPolygonF({ QPointF(440, 90), QPointF(560, 90), QPointF(560, 160), QPointF(440, 160) }), true);
        QCOMPARE(v->view->selected_vector_nodes.count(), 6);

        // Delete: one step; the big square keeps two anchors, the small one is left with none
        pushes.clear();
        QTest::keyClick(view, Qt::Key_Delete);
        QCOMPARE(pushes.count(), 1);
        QCOMPARE(v->vector_shapes.count(), 1);
        QCOMPARE(v->vector_shapes[0].nodes.count(), 2);
        QVERIFY(v->view->selected_vector_nodes.isEmpty());
        QCOMPARE(CurrentStickFigure()->stick_list.contains(v), true); // the stick stays
        view->SetVectorTool(MyView::VT_NONE);

        // selecting another stick drops the anchor selection
        StickData *other = DrawStick(QPointF(600, 100), QPointF(600, 200));
        view->my_animation->UpdateSelection(v);
        v->view->selected_vector_nodes = { qMakePair(0, 0) };
        view->my_animation->UpdateSelection(other);
        QVERIFY(v->view->selected_vector_nodes.isEmpty());
        QCOMPARE(view->VectorStick(), nullptr);
        QCOMPARE(view->my_animation->vector_shape_row, -1);
    }

    // The Transform tool, with real mouse events: a click on a shape selects all its anchors (Shift adds
    // another shape), a drag moves the selection, the box's corner scales it about the opposite corner
    // and its knob turns it about the box centre, one undo step each and none for a click. On empty
    // canvas it lassoes anchors, a click on a shape with only some of them selected takes the whole
    // shape, and a click on empty canvas drops the selection.
    void VectorTransformToolSelectsMovesScalesAndTurns()
    {
        AddFrame();
        view->resize(800, 600);
        view->SetTool(NOTOOL);
        auto at = [this](QPointF p) { return view->mapFromScene(p); };
        auto scene_of = [this, at](QPointF p) { return view->mapToScene(at(p)); };
        auto near = [](QPointF a, QPointF b, qreal tol = 0.01) { return QLineF(a, b).length() < tol; };
        // local (x, y) -> (300 + 100x, 100 + 100y): the big square spans 300..400 x 100..200 and
        // the small one 450..500 x 100..150
        StickData *v = AddVectorStick(QPointF(300, 100), QPointF(300, 200),
                                      { SquareShape(QPointF(0, 0), 1.0, QBrush(Qt::gray)),
                                        SquareShape(QPointF(1.5, 0), 0.5, QBrush(Qt::gray)) });
        auto node_scene = [&](int shape, int node) {
            return v->PolygonTransform().map(v->vector_shapes[shape].nodes[node].pos);
        };
        auto drag = [&](QPointF from, QPointF to) {
            QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(from));
            QTest::mouseMove(view->viewport(), at((from + to) / 2));
            QTest::mouseMove(view->viewport(), at(to));
            QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(to));
        };
        view->SetVectorTool(MyView::VT_TRANSFORM);
        QCOMPARE(view->vector_tool, (int)MyView::VT_TRANSFORM);
        QSignalSpy pushes(view->undo_stack, &QUndoStack::indexChanged);

        // a click inside the big square selects its four anchors; Shift+click adds the small one
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(QPointF(350, 150)));
        QCOMPARE(v->view->selected_vector_nodes.count(), 4);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::ShiftModifier, at(QPointF(475, 125)));
        QCOMPARE(v->view->selected_vector_nodes.count(), 8);
        QCOMPARE(pushes.count(), 0);
        QVERIFY(near(view->VectorSelectionBox().topLeft(), QPointF(300, 100)));
        QVERIFY(near(view->VectorSelectionBox().bottomRight(), QPointF(500, 200)));

        // a drag on a selected shape moves both, as one step
        const QPointF move = scene_of(QPointF(370, 160)) - scene_of(QPointF(350, 150));
        drag(QPointF(350, 150), QPointF(370, 160));
        QCOMPARE(pushes.count(), 1);
        QVERIFY(near(node_scene(0, 0), QPointF(300, 100) + move));
        QVERIFY(near(node_scene(1, 2), QPointF(500, 150) + move));
        QCOMPARE(v->my_line, QLineF(300, 100, 300, 200)); // the shapes moved, not the stick

        // the bottom-right corner, dragged right: the top-left corner stays, x stretches
        QPointF h[9];
        QVERIFY(view->VectorTransformHandles(h));
        const QRectF box0 = view->VectorSelectionBox();
        const QPointF stretch = scene_of(h[2] + QPointF(100, 0)) - scene_of(h[2]);
        const qreal sx = (box0.width() + stretch.x()) / box0.width();
        const qreal sy = (box0.height() + stretch.y()) / box0.height();
        const QPointF before = node_scene(0, 2);
        drag(h[2], h[2] + QPointF(100, 0));
        QCOMPARE(pushes.count(), 2);
        QVERIFY(near(node_scene(0, 0), box0.topLeft()));
        const QPointF scaled(box0.left() + (before.x() - box0.left()) * sx,
                             box0.top() + (before.y() - box0.top()) * sy);
        QVERIFY2(near(node_scene(0, 2), scaled, 0.05),
                 qPrintable(QString("%1,%2 instead of %3,%4").arg(node_scene(0, 2).x()).arg(node_scene(0, 2).y())
                            .arg(scaled.x()).arg(scaled.y())));

        // the knob, swept a quarter turn round the box centre: every anchor turns about it
        QVERIFY(view->VectorTransformHandles(h));
        const QPointF centre = view->VectorSelectionBox().center();
        const QPointF knob = h[8], swept = centre + QPointF(centre.y() - knob.y(), 0);
        const QPointF from = scene_of(knob) - centre, to = scene_of(swept) - centre;
        const qreal turned = std::atan2(to.y(), to.x()) - std::atan2(from.y(), from.x());
        const QPointF p = node_scene(1, 0) - centre;
        const QPointF expected = centre + QPointF(p.x() * cos(turned) - p.y() * sin(turned),
                                                  p.x() * sin(turned) + p.y() * cos(turned));
        drag(knob, swept);
        QCOMPARE(pushes.count(), 3);
        QVERIFY2(near(node_scene(1, 0), expected, 0.05),
                 qPrintable(QString("%1,%2 instead of %3,%4").arg(node_scene(1, 0).x()).arg(node_scene(1, 0).y())
                            .arg(expected.x()).arg(expected.y())));

        // three undos bring the shapes back where they were drawn
        for (int i = 0; i < 3; i++)
            view->undo_stack->undo();
        v = view->VectorStick();
        QVERIFY(v != nullptr);
        QVERIFY(near(node_scene(0, 2), QPointF(400, 200)));
        QVERIFY(near(node_scene(1, 0), QPointF(450, 100)));

        // a lasso on empty canvas picks the two left anchors of the big square...
        const QList<QPointF> loop = { QPointF(280, 80), QPointF(330, 80), QPointF(330, 230), QPointF(280, 230), QPointF(280, 81) };
        QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(loop[0]));
        for (int i = 1; i < loop.count(); i++)
            QTest::mouseMove(view->viewport(), at(loop[i]));
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(loop.last()));
        QCOMPARE(v->view->selected_vector_nodes, (QSet<QPair<int,int>>{ qMakePair(0, 0), qMakePair(0, 3) }));
        // ...a click on that square then takes the whole shape...
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(QPointF(360, 150)));
        QCOMPARE(v->view->selected_vector_nodes.count(), 4);
        // ...and a click on empty canvas drops it, all without an undo step
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(QPointF(600, 400)));
        QVERIFY(v->view->selected_vector_nodes.isEmpty());
        QCOMPARE(pushes.count(), 6); // the three undos only
        view->SetVectorTool(MyView::VT_NONE);
    }

    // The buckets give the topmost shape under the click the Style column's current fill, or its
    // whole border (paint and width), as one undo step each. Copied shapes paste into ANY vector
    // stick where they were drawn, from a buffer that survives a frame change. Inbetweens blend
    // matching shapes anchor by anchor, and are refused, changing nothing, when the two keyframes'
    // shapes differ in count, anchors or open/closed state.
    void VectorBucketCopyPasteAndInbetween()
    {
        struct Restore {
            MyView *v; QPen pen; QBrush brush;
            ~Restore(){ v->my_pen = pen; v->my_brush = brush; v->SetVectorTool(MyView::VT_NONE); }
        } restore{view, view->my_pen, view->my_brush};
        AddFrame();
        view->resize(800, 600);
        view->SetTool(NOTOOL);
        auto at = [this](QPointF p) { return view->mapFromScene(p); };
        StickData *a = AddVectorStick(QPointF(200, 100), QPointF(200, 200),
                                      { SquareShape(QPointF(-0.5, 0), 1.0, QBrush(Qt::gray)),       // 150..250 x 100..200
                                        SquareShape(QPointF(0, 0.5), 0.3, QBrush(Qt::darkGray)) }); // 200..230 x 150..180

        QSignalSpy pushes(view->undo_stack, &QUndoStack::indexChanged);
        view->my_brush = QBrush(Qt::green);
        view->SetVectorTool(MyView::VT_FILL);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(QPointF(215, 165)));
        QCOMPARE(a->vector_shapes[1].brush.color(), QColor(Qt::green)); // the top one under the click
        QCOMPARE(a->vector_shapes[0].brush.color(), QColor(Qt::gray));
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(QPointF(170, 120)));
        QCOMPARE(a->vector_shapes[0].brush.color(), QColor(Qt::green));
        QCOMPARE(pushes.count(), 2);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(QPointF(600, 500)));
        QCOMPARE(pushes.count(), 2); // nothing there: no step
        view->my_pen = QPen(Qt::magenta, 7);
        view->SetVectorTool(MyView::VT_STROKE);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(QPointF(170, 120)));
        QCOMPARE(a->vector_shapes[0].pen.color(), QColor(Qt::magenta));
        QCOMPARE(a->vector_shapes[0].pen.widthF(), 7.0);
        QCOMPARE(a->vector_shapes[1].pen.style(), Qt::NoPen);
        QCOMPARE(pushes.count(), 3);
        QCOMPARE(view->my_animation->vector_shape_row, 0); // the shape painted becomes current
        view->my_brush = QBrush(Qt::yellow);
        view->my_pen = QPen(Qt::cyan, 3);
        view->SetVectorTool(MyView::VT_FILL_STROKE); // both in one click, one step
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(QPointF(215, 165)));
        QCOMPARE(a->vector_shapes[1].brush.color(), QColor(Qt::yellow));
        QCOMPARE(a->vector_shapes[1].pen.color(), QColor(Qt::cyan));
        QCOMPARE(a->vector_shapes[1].pen.widthF(), 3.0);
        QCOMPARE(a->vector_shapes[0].brush.color(), QColor(Qt::green));
        QCOMPARE(pushes.count(), 4);
        view->SetVectorTool(MyView::VT_NONE);

        // copy the big square, paste it into a stick turned the other way: same scene anchors
        QCOMPARE(view->CopyVectorShapes({ 0 }), 1);
        auto scene_anchors = [](StickData *s, int shape) {
            QList<QPointF> points;
            for (const VectorNode &n : s->vector_shapes[shape].nodes)
                points << s->PolygonTransform().map(n.pos);
            return points;
        };
        const QList<QPointF> copied = scene_anchors(a, 0);
        StickData *b = AddVectorStick(QPointF(500, 300), QPointF(420, 240), {});
        QCOMPARE(view->PasteVectorShapes(), QString());
        QCOMPARE(b->vector_shapes.count(), 1);
        QList<QPointF> pasted = scene_anchors(b, 0);
        for (int i = 0; i < copied.count(); i++)
            QVERIFY(QLineF(pasted[i], copied[i]).length() < 1e-6);
        QCOMPARE(b->vector_shapes[0].pen.color(), QColor(Qt::magenta));
        QCOMPARE(b->vector_shapes[0].pen.widthF(), 7.0); // widths stay absolute
        QCOMPARE(view->PasteVectorShapes(), QString()); // the buffer stays: paste again
        QCOMPARE(b->vector_shapes.count(), 2);
        AddFrame();
        StickData *c = AddVectorStick(QPointF(100, 100), QPointF(100, 300), {});
        QCOMPARE(view->PasteVectorShapes(), QString()); // it survives the frame change
        QCOMPARE(c->vector_shapes.count(), 1);
        DrawStick(QPointF(600, 100), QPointF(600, 200)); // a LINE becomes the current stick
        QVERIFY(!view->PasteVectorShapes().isEmpty());

        // inbetweens: the same structure in both keyframes, the anchors moved
        auto keyframe = [&](qreal size) {
            AddFrame();
            AddVectorStick(QPointF(300, 100), QPointF(300, 200),
                           { SquareShape(QPointF(0, 0), size, QBrush(Qt::gray)),
                             SquareShape(QPointF(0, 0), size / 2, QBrush(Qt::gray), false) });
            return CurrentFrame();
        };
        keyframe(0.2);
        keyframe(0.6);
        const int start = view->my_animation->frame_list.count() - 2;
        QCOMPARE(view->GenerateInbetweens(start, 1), QString());
        StickData *mid = view->my_animation->frame_list[start + 1]->stick_figures[0]->stick_list.last();
        QCOMPARE(mid->stick_type, (qint32)StickData::VECTOR);
        QVERIFY(QLineF(mid->vector_shapes[0].nodes[2].pos, QPointF(0.4, 0.4)).length() < 1e-6);
        QVERIFY(QLineF(mid->vector_shapes[1].nodes[2].pos, QPointF(0.2, 0.2)).length() < 1e-6);

        // ...and refused when they differ: one anchor fewer, a shape fewer, open instead of closed
        auto refused = [&](std::function<void(QList<VectorShape>&)> differ) {
            keyframe(0.2);
            StickData *last = keyframe(0.6)->stick_figures[0]->stick_list.last();
            differ(last->vector_shapes);
            const int frames = view->my_animation->frame_list.count();
            QSignalSpy steps(view->undo_stack, &QUndoStack::indexChanged);
            const QString why = view->GenerateInbetweens(frames - 2, 2);
            return !why.isEmpty() && view->my_animation->frame_list.count() == frames && steps.count() == 0;
        };
        QVERIFY(refused([](QList<VectorShape> &s) { s[0].nodes.removeLast(); }));
        QVERIFY(refused([](QList<VectorShape> &s) { s.removeLast(); }));
        QVERIFY(refused([](QList<VectorShape> &s) { s[1].closed = true; }));
    }

    // The rectangle and ellipse tools, dragged with the real mouse, both in the Style column's fill
    // and border. On a vector stick a drag adds one closed shape filling the box, as one undo step,
    // and a plain click adds nothing. In draw mode the shape is painted at release: fill inside,
    // border on the box edge, nothing outside, and the ellipse misses the box's corners.
    void RectangleAndEllipseToolsDrawShapesAndPixels()
    {
        struct Restore {
            MyView *v; QPen pen; QBrush brush; BrushStroke stroke;
            ~Restore(){ v->my_pen = pen; v->my_brush = brush; v->my_stroke_brush = stroke;
                        v->SetVectorTool(MyView::VT_NONE); }
        } restore{view, view->my_pen, view->my_brush, view->my_stroke_brush};
        view->my_brush = QBrush(Qt::red);
        view->my_pen = QPen(Qt::blue, 4);
        view->my_stroke_brush = BrushStroke(); // a plain pen border
        AddFrame();
        view->resize(800, 600);
        view->SetTool(NOTOOL);
        auto at = [this](QPointF p) { return view->mapFromScene(p); };
        auto drag = [&](QPointF from, QPointF to) {
            QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(from));
            QTest::mouseMove(view->viewport(), at((from + to) / 2));
            QTest::mouseMove(view->viewport(), at(to));
            QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(to));
        };
        StickData *v = AddVectorStick(QPointF(300, 100), QPointF(300, 200), {});
        QSignalSpy pushes(view->undo_stack, &QUndoStack::indexChanged);

        view->SetVectorTool(MyView::VT_RECT);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(QPointF(100, 100)));
        QCOMPARE(v->vector_shapes.count(), 0);
        QCOMPARE(pushes.count(), 0);
        drag(QPointF(200, 160), QPointF(100, 100)); // any drag direction
        QCOMPARE(v->vector_shapes.count(), 1);
        QCOMPARE(pushes.count(), 1);
        const QTransform to_scene = v->PolygonTransform();
        const VectorShape &rect = v->vector_shapes[0];
        QVERIFY(rect.closed);
        QCOMPARE(rect.brush.color(), QColor(Qt::red));
        QCOMPARE(rect.pen.color(), QColor(Qt::blue));
        QCOMPARE(rect.pen.widthF(), 4.0);
        QCOMPARE(rect.nodes.count(), 4);
        QVERIFY(QLineF(to_scene.map(rect.nodes[0].pos), QPointF(100, 100)).length() < 1.5);
        QVERIFY(QLineF(to_scene.map(rect.nodes[2].pos), QPointF(200, 160)).length() < 1.5);

        view->SetVectorTool(MyView::VT_ELLIPSE);
        drag(QPointF(400, 300), QPointF(500, 360));
        QCOMPARE(v->vector_shapes.count(), 2);
        QCOMPARE(pushes.count(), 2);
        QCOMPARE(view->my_animation->vector_shape_row, 1);
        const VectorShape &ellipse = v->vector_shapes[1];
        QVERIFY(ellipse.closed && ellipse.nodes.count() == 4 && ellipse.nodes[0].smooth);
        const QRectF bounds = VectorPath(ellipse, to_scene).boundingRect();
        QVERIFY2(qAbs(bounds.left() - 400) < 1.5 && qAbs(bounds.right() - 500) < 1.5
                 && qAbs(bounds.top() - 300) < 1.5 && qAbs(bounds.bottom() - 360) < 1.5,
                 "the ellipse does not fill its box");
        QVERIFY(!VectorPath(ellipse, to_scene).contains(QPointF(403, 303))); // the corner is outside
        view->SetVectorTool(MyView::VT_NONE);

        // pixels: same drags in draw mode (the canvas centre sits on the viewport centre)
        StickData *stick = DrawStick(QPointF(100, 100), QPointF(200, 100));
        view->EnterDrawMode(stick, false);
        QImage &canvas = *view->draw_canvas;
        const QPoint c(canvas.width()/2, canvas.height()/2);
        const QPointF centre = view->mapToScene(view->viewport()->rect()).boundingRect().center();
        auto looks = [&canvas](QPoint p, QColor want) { // antialiasing may blend an edge pixel a little
            const QColor got = canvas.pixelColor(p);
            return qAbs(got.red() - want.red()) < 40 && qAbs(got.green() - want.green()) < 40
                && qAbs(got.blue() - want.blue()) < 40 && got.alpha() > 200;
        };
        view->SetDrawTool(MyView::DT_ELLIPSE);
        drag(centre - QPointF(20, 20), centre + QPointF(20, 20));
        QVERIFY(looks(c, Qt::red));                               // filled
        QVERIFY(looks(c + QPoint(0, 20), Qt::blue));              // bordered
        QCOMPARE(qAlpha(canvas.pixel(c + QPoint(18, 18))), 0);   // the ellipse misses the corner
        // the canvas may be turned against the scene (draw_disp), so the checks stay symmetric about c
        view->SetDrawTool(MyView::DT_RECT);
        drag(centre - QPointF(60, 60), centre + QPointF(60, 60)); // over the ellipse
        QVERIFY(looks(c + QPoint(18, 18), Qt::red));              // filled where the ellipse was not
        QVERIFY(looks(c + QPoint(60, 0), Qt::blue));
        QVERIFY(looks(c + QPoint(-60, 0), Qt::blue));
        QVERIFY(looks(c + QPoint(59, 59), Qt::blue));             // the corner
        QCOMPARE(qAlpha(canvas.pixel(c + QPoint(80, 0))), 0);    // nothing outside
        QVERIFY(!view->draw_shaping);
        view->ExitDrawMode();
        view->SetTool(NOTOOL);
    }

    // The Style column acts on a vector stick's CURRENT SHAPE, which is what it paints: the Apply
    // buttons (SetGraphics()) write it, "all" writes every shape, and selecting the stick makes
    // its top shape current. Converting the stick away drops its shapes.
    void VectorStyleTargetsTheCurrentShape()
    {
        struct Restore {
            MyView *v; QBrush brush;
            ~Restore(){ v->my_brush = brush; }
        } restore{view, view->my_brush};
        AddFrame();
        StickData *v = AddVectorStick(QPointF(300, 100), QPointF(300, 200),
                                      { SquareShape(QPointF(0, 0), 0.5, QBrush(Qt::gray)),
                                        SquareShape(QPointF(0, 0), 0.3, QBrush(Qt::gray)) });
        QCOMPARE(view->my_animation->vector_shape_row, 1); // selecting it made the top shape current
        QCOMPARE(view->my_animation->CurrentVectorShape(v), 1);
        view->my_brush = QBrush(Qt::yellow);
        view->SetGraphics(false, ATTRIBUTE_BRUSHCOLOR);
        QCOMPARE(v->vector_shapes[1].brush.color(), QColor(Qt::yellow));
        QCOMPARE(v->vector_shapes[0].brush.color(), QColor(Qt::gray));
        QCOMPARE(v->Paint(1).brush, &v->vector_shapes[1].brush);
        QCOMPARE(v->Paint(-1).brush, &v->brush); // no current shape: the stick's own
        view->my_brush = QBrush(Qt::cyan);
        view->SetGraphics(true, ATTRIBUTE_BRUSHCOLOR);
        QCOMPARE(v->vector_shapes[0].brush.color(), QColor(Qt::cyan));
        QCOMPARE(v->vector_shapes[1].brush.color(), QColor(Qt::cyan));

        view->ConvertStick(v, StickData::POLYGON);
        QVERIFY(v->vector_shapes.isEmpty());
        QCOMPARE(view->my_animation->CurrentVectorShape(v), -1);
    }

    // A tile with no symmetry, so any turn or slide of it changes the picture.
    static QBrush CornerTile()
    {
        QImage tile(16, 16, QImage::Format_ARGB32);
        tile.fill(Qt::white);
        QPainter painter(&tile);
        painter.fillRect(0, 0, 8, 6, Qt::black);
        painter.end();
        QBrush brush(tile);
        brush.setTransform(QTransform::fromScale(2, 2) * QTransform().rotate(20));
        return brush;
    }

    // "Texture follows stick" says what the texture is anchored to, not where it is: switching it
    // leaves the picture as it was, for a fill and a border, repeating or not, on the types that
    // fill in the stick's frame, in scene coordinates, and on a vector stick's shape.
    void TogglingFollowsStickKeepsTheTextureInPlace()
    {
        auto render = [](StickData *data) {
            QGraphicsScene render_scene;
            render_scene.setSceneRect(0, 0, 300, 300);
            render_scene.addItem(new StickGraphicsItem(data)); // the scene owns the view
            QImage img(300, 300, QImage::Format_ARGB32);
            img.fill(Qt::red);
            QPainter painter(&img);
            render_scene.render(&painter, QRectF(0, 0, 300, 300), QRectF(0, 0, 300, 300));
            painter.end();
            return img;
        };
        auto differing = [](const QImage &a, const QImage &b) {
            int count = 0;
            for(int y = 0; y < a.height(); y++)
                for(int x = 0; x < a.width(); x++)
                    count += qAbs(qGray(a.pixel(x, y)) - qGray(b.pixel(x, y))) > 60;
            return count;
        };
        for(qint32 type : { qint32(StickData::RECT), qint32(StickData::LINE), qint32(StickData::VECTOR) })
            for(bool tiled : { true, false }){
                StickData data;
                data.stick_type = type;
                data.my_line = QLineF(110, 100, 190, 200);
                data.img_angle = float(-qAtan2(data.my_line.dx(), data.my_line.dy()) * 180.0 / M_PI);
                data.img_w_scale = 80;
                if(type == StickData::VECTOR)
                    data.vector_shapes << SquareShape(QPointF(-0.3, 0.1), 0.8, QBrush(Qt::gray));
                const StickData::PaintRef paint = data.Paint(0);
                *paint.brush = CornerTile();
                *paint.texture_tiled = tiled;
                *paint.pen = QPen(CornerTile(), type == StickData::LINE ? 30 : 12);
                const QImage before = render(&data);

                *paint.brush_follows_stick = false; // the flag alone turns it: this can be seen
                QVERIFY(differing(before, render(&data)) > 500);
                *paint.brush_follows_stick = true;

                StickGraphicsItem::SetPaintFollows(&data, paint, false);
                QVERIFY(!*paint.brush_follows_stick);
                const int off = differing(before, render(&data));
                QVERIFY2(off < 60, qPrintable(QString("type %1 tiled %2: %3 px").arg(type).arg(tiled).arg(off)));
                if(tiled) // the handle stands this far from the stick
                    QVERIFY(QLineF(QPointF(), ReadTextureXf(*paint.brush).offset).length() < 32);

                StickGraphicsItem::SetPaintFollows(&data, paint, true); // ...and back: as it started
                QVERIFY(ReadTextureXf(*paint.brush).offset.manhattanLength() < 1e-6);
                QVERIFY(qAbs(ReadTextureXf(*paint.brush).angle - 20.0) < 1e-6);
            }
    }

    // The texture handle aims the CURRENT SHAPE of a vector stick, fill and border: a drag edits that
    // shape alone, with the selection tool and with the vector Transform tool, one undo step each.
    void TextureArrowEditsTheCurrentVectorShape()
    {
        struct Restore {
            MyView *v;
            ~Restore(){
                v->show_fill_texture_arrow = v->show_stroke_texture_arrow = false;
                v->ExitVectorMode();
                v->tool = NOTOOL;
            }
        } restore{view};
        AddFrame();
        view->resize(800, 600);
        StickData *v = AddVectorStick(QPointF(300, 100), QPointF(300, 300),
                                      { SquareShape(QPointF(-0.5, 0), 1.0, CornerTile()),
                                        SquareShape(QPointF(-0.5, 0), 1.0, CornerTile()) });
        v->vector_shapes[1].pen = QPen(CornerTile(), 10);
        view->SetTool(NOTOOL);
        view->undo_stack->clear(); // a full stack (MAXUNDO) would hide the steps counted below
        QPointF tail, tip;
        for(bool for_fill : { true, false })
            for(int vector_tool : { int(MyView::VT_NONE), int(MyView::VT_TRANSFORM) }){
                view->show_fill_texture_arrow = for_fill;
                view->show_stroke_texture_arrow = !for_fill;
                if(vector_tool == MyView::VT_NONE)
                    view->ExitVectorMode();
                else
                    view->SetVectorTool(vector_tool);
                // a vector tool rides over the canvas tool, still DRAWVECTOR after drawing the stick
                view->tool = vector_tool == MyView::VT_NONE ? NOTOOL : DRAWVECTOR;
                QVERIFY(view->TextureArrowPoints(for_fill, &tail, &tip));
                v = CurrentStickFigure()->stick_list.last();
                const StickData::PaintRef paint = v->Paint(1);
                const QPointF start = ReadTextureXf(for_fill ? *paint.brush : paint.pen->brush()).offset;
                const QBrush other = v->vector_shapes[0].brush;
                const int steps = view->undo_stack->index();
                QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(tail));
                QTest::mouseMove(view->viewport(), view->mapFromScene(tail + QPointF(25, 0)));
                QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                                    view->mapFromScene(tail + QPointF(25, 0)));
                QCOMPARE(view->undo_stack->index(), steps + 1);
                v = CurrentStickFigure()->stick_list.last();
                const StickData::PaintRef after = v->Paint(1);
                const QPointF end = ReadTextureXf(for_fill ? *after.brush : after.pen->brush()).offset;
                QVERIFY2(qAbs(QLineF(start, end).length() - 25.0) < 1.5,
                         qPrintable(QString("fill %1 tool %2").arg(for_fill).arg(vector_tool)));
                QCOMPARE(v->vector_shapes[0].brush, other);
                QCOMPARE(view->my_animation->vector_shape_row, 1); // the press did not pick a shape
            }
        view->my_animation->vector_shape_row = -1; // no current shape: nothing to aim at
        QVERIFY(!view->TextureArrowPoints(false, &tail, &tip));
        view->my_animation->vector_shape_row = 1;
    }

    // A shape masked by another turns transparent where the mask is, in proportion to the mask's
    // alpha (inverted: shown only there); a hidden mask still masks, and a masked mask cuts with
    // what is left of it. Masks survive the stream and Clone(), a loop read from a file is broken,
    // and on the live canvas the setter is one undo step that refuses loops, while reorder,
    // copy/paste and delete keep every mask on the shape it named (a deleted mask is cleared).
    void VectorShapeMasksCutCompoundAndFollowEdits()
    {
        StickData v;
        v.stick_type = StickData::VECTOR;
        v.my_line = QLineF(100, 50, 100, 150); // pointing down: local (x, y) -> (100 + 100x, 50 + 100y)
        v.img_angle = 0;
        v.vector_shapes << SquareShape(QPointF(-0.4, 0.1), 0.8, QBrush(Qt::red))     // scene 60..140
                        << SquareShape(QPointF(-0.1, 0.4), 0.6, QBrush(Qt::blue))    // scene 90..150
                        << SquareShape(QPointF(0.15, 0.35), 0.8, QBrush(Qt::green)); // 115..195 x 85..165
        auto render = [](StickData *data) {
            QGraphicsScene render_scene;
            render_scene.setSceneRect(0, 0, 200, 200);
            render_scene.addItem(new StickGraphicsItem(data)); // the scene owns the view
            QImage img(200, 200, QImage::Format_ARGB32);
            img.fill(Qt::white);
            QPainter painter(&img);
            render_scene.render(&painter, QRectF(0, 0, 200, 200), QRectF(0, 0, 200, 200));
            painter.end();
            return img;
        };
        const QPoint only_red(70, 70), red_and_blue(100, 120), all_three(130, 120);
        v.vector_shapes[1].visible = false; // the masks are hidden: only the red shape paints
        v.vector_shapes[2].visible = false;

        v.vector_shapes[0].mask = 1;
        QImage img = render(&v);
        QCOMPARE(img.pixelColor(only_red), QColor(Qt::red));
        QCOMPARE(img.pixelColor(red_and_blue), QColor(Qt::white)); // cut where the (hidden) mask is
        v.vector_shapes[0].mask_inverted = true;
        img = render(&v);
        QCOMPARE(img.pixelColor(only_red), QColor(Qt::white));     // shown only inside the mask
        QCOMPARE(img.pixelColor(red_and_blue), QColor(Qt::red));
        v.vector_shapes[0].mask_inverted = false;
        v.vector_shapes[1].brush = QBrush(QColor(0, 0, 255, 128)); // a half-opaque mask: half the red
        const QColor half = render(&v).pixelColor(red_and_blue);
        QCOMPARE(half.red(), 255);
        QVERIFY2(qAbs(half.green() - 128) <= 3, qPrintable(half.name()));
        v.vector_shapes[1].brush = QBrush(Qt::blue);
        v.vector_shapes[1].mask = 2; // the mask is masked: where green cuts blue, red is kept
        img = render(&v);
        QCOMPARE(img.pixelColor(red_and_blue), QColor(Qt::white));
        QCOMPARE(img.pixelColor(all_three), QColor(Qt::red));
        QVERIFY(MaskChainReaches(v.vector_shapes, 0, 2)); // 0 -> 1 -> 2: masking 2 with 0 would loop
        QVERIFY(!MaskChainReaches(v.vector_shapes, 2, 0));

        // pure index bookkeeping: moving the last shape to the back keeps both masks on their shapes
        QList<VectorShape> list(4);
        list[0].mask = 3;
        list[3].mask = 1;
        ReorderVectorShape(list, 3, 0); // now old 3, old 0, old 1, old 2
        QCOMPARE(list[1].mask, 0);
        QCOMPARE(list[0].mask, 2);

        // the stream and Clone() keep the masks; a loop (only a corrupt file can hold one) is broken
        // on load, and rendering it before that still ends
        v.vector_shapes[1].mask_inverted = true;
        StickData *clone = v.Clone();
        auto stream_through = [](const StickData &source, StickData &loaded) {
            QByteArray bytes;
            {
                QDataStream out(&bytes, QIODevice::WriteOnly);
                out << source;
            }
            QDataStream in(&bytes, QIODevice::ReadOnly);
            in >> loaded;
            QCOMPARE(in.status(), QDataStream::Ok);
            QVERIFY(in.atEnd());
        };
        StickData loaded;
        stream_through(v, loaded);
        for (const StickData *copy : { static_cast<const StickData*>(&loaded), static_cast<const StickData*>(clone) }) {
            QCOMPARE(copy->vector_shapes[0].mask, 1);
            QCOMPARE(copy->vector_shapes[1].mask, 2);
            QCOMPARE(copy->vector_shapes[2].mask, VectorShape::NO_MASK);
            QVERIFY(copy->vector_shapes[1].mask_inverted);
            QVERIFY(!copy->vector_shapes[0].mask_inverted);
        }
        delete clone;
        v.vector_shapes[2].mask = 0;
        render(&v);
        StickData unlooped;
        stream_through(v, unlooped);
        for (int i = 0; i < unlooped.vector_shapes.size(); i++)
            QVERIFY(!MaskChainReaches(unlooped.vector_shapes, unlooped.vector_shapes[i].mask, i));

        // live canvas: MyView::SetVectorShapeMask() (the panel's mask selector and Invert box)
        AddFrame();
        StickData *a = AddVectorStick(QPointF(200, 100), QPointF(200, 200),
                                      { SquareShape(QPointF(-0.5, 0), 1.0, QBrush(Qt::gray)),
                                        SquareShape(QPointF(0, 0.5), 0.3, QBrush(Qt::darkGray)),
                                        SquareShape(QPointF(-0.2, 0.2), 0.3, QBrush(Qt::black)) });
        QSignalSpy steps(view->undo_stack, &QUndoStack::indexChanged);
        QVERIFY(view->SetVectorShapeMask(0, 1, false));
        QVERIFY(view->SetVectorShapeMask(1, 2, true));
        QCOMPARE(steps.count(), 2);
        QVERIFY(!view->SetVectorShapeMask(2, 0, false)); // 2 -> 0 -> 1 -> 2
        QVERIFY(!view->SetVectorShapeMask(0, 0, false)); // itself
        QVERIFY(!view->SetVectorShapeMask(0, 1, false)); // what it already has
        QCOMPARE(steps.count(), 2);
        auto mask_colour = [&a](int i) { return a->vector_shapes[a->vector_shapes[i].mask].brush.color(); };

        QVERIFY(view->MoveVectorShape(1, +1)); // dark grey to the front: the masks follow
        QCOMPARE(a->vector_shapes[2].brush.color(), QColor(Qt::darkGray));
        QCOMPARE(mask_colour(0), QColor(Qt::darkGray));
        QCOMPARE(mask_colour(2), QColor(Qt::black));
        QVERIFY(a->vector_shapes[2].mask_inverted);
        QCOMPARE(a->vector_shapes[1].mask, VectorShape::NO_MASK);

        // copy grey and dark grey (black stays behind): grey keeps its mask, dark grey loses it
        QCOMPARE(view->CopyVectorShapes({ 0, 2 }), 2);
        QCOMPARE(view->PasteVectorShapes(), QString());
        QCOMPARE(a->vector_shapes.size(), 5);
        QCOMPARE(a->vector_shapes[3].mask, 4);
        QCOMPARE(a->vector_shapes[4].mask, VectorShape::NO_MASK);
        QVERIFY(!a->vector_shapes[4].mask_inverted);

        QVERIFY(view->DeleteVectorShapes({ 2 })); // the first dark grey: grey's mask goes with it
        QCOMPARE(a->vector_shapes[0].mask, VectorShape::NO_MASK);
        QVERIFY(!a->vector_shapes[0].mask_inverted);
        QCOMPARE(a->vector_shapes[2].mask, 3); // the pasted pair moved down one place together
        QCOMPARE(mask_colour(2), QColor(Qt::darkGray));

        view->undo_stack->undo(); // the delete
        a = view->VectorStick();
        QVERIFY(a != nullptr);
        QCOMPARE(a->vector_shapes.size(), 5);
        QCOMPARE(mask_colour(0), QColor(Qt::darkGray));
    }

    // Layer options travel in the StickFigureData v2 trailer, a v1 record still loads (all off,
    // raised to current), and an options change through the dialog's flow
    // (Widget::ShowLayerOptions()) is one undo step
    void LayerOptionsRoundTripThroughStreamAndUndo()
    {
        LayerOptions options;
        options.opacity = 0.5;
        options.outer_shadow.enabled = true;
        options.outer_shadow.distance = 7.5;
        options.outer_shadow.color = QColor(10, 20, 30, 40);
        options.glow.enabled = true;
        options.glow.inside = true;
        options.colorize.opacity = 0.25;
        options.blur.enabled = true;
        options.blur.intensity = 3.5;
        options.pixelate.size = 12;

        StickFigureData written;
        written.layer_options = options;
        QByteArray bytes;
        {
            QDataStream out(&bytes, QIODevice::WriteOnly);
            out << written;
        }
        StickFigureData read;
        {
            QDataStream in(bytes);
            in >> read;
        }
        QVERIFY(read.layer_options == options);
        QVERIFY(read.Clone()->layer_options == options); // leaks one empty record: fine in a test

        StickFigureData old_record;
        old_record.version = 1;
        old_record.layer_options = options; // v1 has no trailer: must NOT be written
        QByteArray old_bytes;
        {
            QDataStream out(&old_bytes, QIODevice::WriteOnly);
            out << old_record;
        }
        StickFigureData old_read;
        {
            QDataStream in(old_bytes);
            in >> old_read;
            QCOMPARE(in.status(), QDataStream::Ok);
            QVERIFY(in.atEnd());
        }
        QVERIFY(old_read.layer_options == LayerOptions());
        QCOMPARE(old_read.version, StickFigureData::CURRENT_VERSION);

        // replicates Widget::ShowLayerOptions() accepting `options`
        AddFrame();
        DrawStick(QPointF(100, 100), QPointF(100, 200));
        StickFigure *figure = CurrentStickFigure();
        QCOMPARE(figure->version, int(StickFigureData::CURRENT_VERSION));
        view->StoreUndo();
        figure->layer_options = options;
        CurrentFrame()->SyncLayerEffects();
        QVERIFY(ExtractStickFigureData(*figure)->layer_options == options); // leaks: fine in a test

        view->undo_stack->undo();
        QVERIFY(CurrentFrame()->stick_figures[0]->layer_options == LayerOptions());
        QVERIFY(CurrentFrame()->stick_figures[0]->layer_group == nullptr);
        view->undo_stack->redo();
        QVERIFY(CurrentFrame()->stick_figures[0]->layer_options == options);
        QVERIFY(CurrentFrame()->stick_figures[0]->layer_group != nullptr); // MoveToFrame() synced it
    }

    // inbetweens blend every number and colour; the switches and the glow type are the base
    // frame's (the current one, here the end keyframe)
    void LayerOptionsInterpolateExceptSwitches()
    {
        AddFrame();
        DrawStick(QPointF(100, 100), QPointF(100, 200));
        Frame *start_frame = CurrentFrame();
        LayerOptions &start = CurrentStickFigure()->layer_options;
        start.outer_shadow.distance = 2;
        start.outer_shadow.color = QColor(0, 0, 0);
        start.glow.inside = true;
        start.opacity = 1;
        AddFrame();
        DrawStick(QPointF(200, 100), QPointF(200, 300));
        LayerOptions &end = CurrentStickFigure()->layer_options;
        end.outer_shadow.enabled = true;
        end.outer_shadow.distance = 10;
        end.outer_shadow.color = QColor(200, 0, 0);
        end.glow.inside = false;
        end.opacity = 0.5;
        start.pixelate.size = 4;
        end.pixelate.size = 12;
        end.blur.enabled = true;
        const int start_index = start_frame->frame_number;

        QCOMPARE(view->GenerateInbetweens(start_index, 1), QString());
        const LayerOptions &middle = view->my_animation->frame_list[start_index + 1]
                ->stick_figures[0]->layer_options;
        QCOMPARE(middle.outer_shadow.distance, 6.0);
        QCOMPARE(middle.outer_shadow.color, QColor(100, 0, 0));
        QCOMPARE(middle.opacity, 0.75);
        QVERIFY(middle.outer_shadow.enabled); // base = end keyframe
        QVERIFY(!middle.glow.inside);
        QCOMPARE(middle.pixelate.size, 8.0);
        QVERIFY(middle.blur.enabled);

        view->undo_stack->undo();
        view->MoveToFrame(view->my_animation->frame_list.last()); // later tests append frames
    }

    // while a figure's options are active its views (drawn later too) sit in one LayerGroupItem
    // at its top stick's depth; a Refresh() keeps them there; turning the options off undoes it
    void ActiveLayerOptionsGroupTheFigureViews()
    {
        AddFrame();
        StickData *first = DrawStick(QPointF(100, 100), QPointF(100, 200));
        StickData *second = DrawStick(QPointF(100, 200), QPointF(150, 250));
        StickFigure *figure = CurrentStickFigure();
        figure->layer_options.outline.enabled = true;
        CurrentFrame()->SyncLayerEffects();
        QGraphicsItem *group = figure->layer_group;
        QVERIFY(group != nullptr);
        QCOMPARE(group->scene(), scene);
        QCOMPARE(first->view->parentItem(), group);
        QCOMPARE(second->view->parentItem(), group);
        QCOMPARE(group->zValue(), qMax(first->z, second->z));
        const QPointF on_first = first->my_line.center();
        QVERIFY(scene->items(on_first).contains(first->view)); // picking still reaches it
        QVERIFY(!scene->items(on_first).contains(group));

        CurrentFrame()->Refresh(0);
        QCOMPARE(first->view->parentItem(), group);

        // a stick added by a path that never syncs joins through MyView::QueueLayerSync()
        StickData *third = DrawStick(QPointF(150, 250), QPointF(200, 250));
        QCoreApplication::processEvents();
        QCOMPARE(third->view->parentItem(), group);

        figure->layer_options = LayerOptions();
        CurrentFrame()->SyncLayerEffects();
        QVERIFY(figure->layer_group == nullptr);
        for (StickData *s : { first, second, third }) {
            QVERIFY(s->view->parentItem() == nullptr);
            QCOMPARE(s->view->scene(), scene);
        }
    }

    // samctl (controlserver.cpp): a client command runs the same code path as the user's input
    // and is not echoed back; the user's own input is recorded as the commands that replay it,
    // and a dialog's answer is recorded AFTER the click that opened it, although Qt runs the
    // click's handler (and the whole dialog) before the recorder's later-connected slot
    void ControlServerDrivesTheUiAndRecordsTheUser()
    {
        // declared right before LayerEffectsRecomposeOnlyWhenTheLayerChanges, the first other slot
        // that shows the view: earlier slots (DrawModeUnderAnInheritedGlobalTransform) assume a view
        // never shown
        AddFrame();
        // later slots run hidden, at the old size, zoom and scroll (a `mouse` command may scroll)
        struct Restore {
            MyView *v; QSize size; QTransform transform; int h, vs;
            ~Restore() {
                v->hide();
                // until the platform has unexposed it: a slot showing the view right after would
                // otherwise pass qWaitForWindowExposed() on the stale state and paint nothing
                QTest::qWaitFor([this]{ return !v->windowHandle() || !v->windowHandle()->isExposed(); }, 2000);
                v->resize(size);
                v->setTransform(transform);
                v->horizontalScrollBar()->setValue(h);
                v->verticalScrollBar()->setValue(vs);
            }
        } restore{ view, view->size(), view->transform(),
                   view->horizontalScrollBar()->value(), view->verticalScrollBar()->value() };
        view->resize(800, 600);
        view->show();
        QVERIFY(QTest::qWaitForWindowExposed(view));
        QPushButton *ask = new QPushButton(QStringLiteral("ask"), view);
        ask->setObjectName(QStringLiteral("askButton"));
        QString answered;
        connect(ask, &QPushButton::clicked, view, [&]{
            answered = QInputDialog::getText(view, QStringLiteral("Ask"), QStringLiteral("Text:"));
        });
        ask->show();
        QCoreApplication::processEvents(); // Show event: the recorder hooks the button

        ControlServer control(view, view, false);
        QStringList echoed;
        connect(&control, &ControlServer::Echoed, &control, [&](const QString &line){ echoed << line; });

        // client: synthetic canvas input draws, as DrawViaRealMouseEvents does with QTest
        view->SetTool(DRAW);
        const int sticks_before = CurrentStickFigure()->stick_list.count();
        QCOMPARE(control.Execute(QStringLiteral("mouse click 100 100")), QStringLiteral("ok"));
        QCOMPARE(control.Execute(QStringLiteral("mouse click 100 200")), QStringLiteral("ok"));
        QCOMPARE(CurrentStickFigure()->stick_list.count(), sticks_before + 1);
        view->SetTool(NOTOOL);
        // client: a queued answer fills the dialog the click opens
        QCOMPARE(control.Execute(QStringLiteral("answer text \"hello world\"")), QStringLiteral("ok"));
        QCOMPARE(control.Execute(QStringLiteral("click askButton")), QStringLiteral("ok"));
        QCOMPARE(answered, QStringLiteral("hello world"));
        QVERIFY2(echoed.isEmpty(), qPrintable(echoed.join(" | ")));
        QVERIFY(control.Execute(QStringLiteral("click noSuchThing")).startsWith(QLatin1String("err ")));
        const QJsonObject state = QJsonDocument::fromJson(
                    control.Execute(QStringLiteral("state")).mid(3).toUtf8()).object();
        QCOMPARE(state.value(QStringLiteral("frames")).toInt(), view->my_animation->frame_list.size());

        // user: a shift-click on the canvas, in scene coordinates
        const QPoint at = view->mapFromScene(QPointF(300, 300));
        const QPointF scene = view->mapToScene(at);
        const QString xy = QString::number(scene.x()) + " " + QString::number(scene.y());
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::ShiftModifier, at);
        QCOMPARE(echoed, QStringList({"mouse press " + xy + " left shift", "mouse release " + xy + " left shift"}));
        echoed.clear();

        // user: the click that opens the dialog comes first, then what was typed in it
        QTimer typist;
        connect(&typist, &QTimer::timeout, [&]{
            if(auto *input = qobject_cast<QInputDialog *>(QApplication::activeModalWidget())){
                input->setTextValue(QStringLiteral("typed"));
                input->accept();
            }
        });
        typist.start(10);
        ask->click();
        QCOMPARE(answered, QStringLiteral("typed"));
        QCOMPARE(echoed, QStringList({"click askButton", "dialog text typed"}));
        delete ask;
    }

    // LayerEffect reuses its composed image: repaints the layer took no part in (idle, hover, a
    // viewport update) must not run ApplyLayerEffects() again; a change of one of its sticks must
    void LayerEffectsRecomposeOnlyWhenTheLayerChanges()
    {
        AddFrame();
        StickData *first = DrawStick(QPointF(100, 100), QPointF(100, 200));
        DrawStick(QPointF(100, 200), QPointF(150, 250));
        CurrentStickFigure()->layer_options.glow.enabled = true;
        CurrentFrame()->SyncLayerEffects();
        struct Hide { MyView *shown; ~Hide() { shown->hide(); } } hide{ view }; // later slots run hidden
        view->resize(800, 600);
        view->show();
        QVERIFY(QTest::qWaitForWindowExposed(view));
        auto paint = [this]{ QCoreApplication::processEvents(); view->viewport()->repaint(); };
        paint();
        QVERIFY(layer_effects_runs.loadRelaxed() > 0); // the effect does paint

        int before = layer_effects_runs.loadRelaxed();
        paint();
        paint();
        const int idle = layer_effects_runs.loadRelaxed() - before;

        // a press left over by an earlier slot would make these moves a drag of the current stick
        // (a real change, rightly recomposed): hover means no button down
        is_pressed = false;
        before = layer_effects_runs.loadRelaxed();
        for (int i = 0; i < 5; i++) {
            QTest::mouseMove(view->viewport(), view->mapFromScene(QPointF(300 + 10*i, 300)));
            paint();
        }
        const int hover = layer_effects_runs.loadRelaxed() - before;

        before = layer_effects_runs.loadRelaxed();
        view->viewport()->update();
        paint();
        const int viewport = layer_effects_runs.loadRelaxed() - before;

        // update() on a stick that looks the same: Qt drops its cached source, the pixels match
        before = layer_effects_runs.loadRelaxed();
        first->view->update();
        paint();
        const int same_pixels = layer_effects_runs.loadRelaxed() - before;

        before = layer_effects_runs.loadRelaxed();
        first->my_line.translate(5, 0);
        first->view->Refresh(0);
        paint();
        const int changed = layer_effects_runs.loadRelaxed() - before;
        qDebug() << "recompositions: idle" << idle << "hover" << hover << "viewport" << viewport
                 << "same pixels" << same_pixels << "stick moved" << changed;
        QCOMPARE(idle, 0);
        QCOMPARE(hover, 0);
        QCOMPARE(viewport, 0);
        QCOMPARE(same_pixels, 0);
        QVERIFY(changed >= 1);

        // "Fast move" (MyView::mouseMoveEvent sets the pause while a button is down): a change
        // during the pause composes nothing, the release (ResumeLayerEffects()) composes it once
        view->layer_effects_paused = true;
        before = layer_effects_runs.loadRelaxed();
        first->my_line.translate(5, 0);
        first->view->Refresh(0);
        paint();
        QCOMPARE(layer_effects_runs.loadRelaxed() - before, 0);
        view->ResumeLayerEffects();
        paint();
        QCOMPARE(layer_effects_runs.loadRelaxed() - before, 1);

        // zoomed in far past the viewport: only the visible part of the layer is composed (the
        // whole layer at x16 is several megapixels), and the glow still shows around the stick
        struct Zoom { MyView *zoomed; QTransform old; ~Zoom() { zoomed->setTransform(old); } } zoom{ view, view->transform() };
        view->scale(16, 16);
        view->centerOn(first->my_line.center());
        before = layer_effects_runs.loadRelaxed();
        paint();
        QVERIFY(layer_effects_runs.loadRelaxed() - before >= 1);
        const int reach = int((CurrentStickFigure()->layer_options.Reach() + 2) * 16) + 1;
        const QSize viewport_size = view->viewport()->size() * view->devicePixelRatioF();
        QVERIFY2(layer_effects_pixels.loadRelaxed() <= (viewport_size.width() + 2*reach) * (viewport_size.height() + 2*reach),
                 qPrintable(QString::number(layer_effects_pixels.loadRelaxed())));
        before = layer_effects_runs.loadRelaxed();
        paint();
        QCOMPARE(layer_effects_runs.loadRelaxed() - before, 0); // and it is cached like any other
    }

    // runs right after LayerEffectsRecomposeOnlyWhenTheLayerChanges, on its glowing frame whose
    // stick it moved: the group's BSP index entry still holds the pre-move rect. removeItem() of
    // the group on frame leave left it in stale leaves and the next repaint drew the off-scene
    // group, crashing in LayerEffect::drawSource() (StickFigure::DropLayerGroup())
    void LeavingAFrameWithLayerEffectsKeepsTheCanvasPaintable()
    {
        Frame *glowing = CurrentFrame();
        StickFigure *figure = CurrentStickFigure();
        QVERIFY(figure->layer_group != nullptr);
        Frame *added = AddFrame();
        QVERIFY(figure->layer_group == nullptr);
        struct Hide { MyView *shown; ~Hide() { shown->hide(); } } hide{ view };
        view->resize(800, 600);
        view->show();
        QVERIFY(QTest::qWaitForWindowExposed(view));
        QCoreApplication::processEvents();
        view->viewport()->repaint(); // crashed here

        // a revisit rebuilds the group around the frame's views
        view->MoveToFrame(glowing);
        QVERIFY(figure->layer_group != nullptr);
        QCOMPARE(figure->layer_group->scene(), view->scene());
        for (StickData *s : figure->stick_list)
            QCOMPARE(s->view->parentItem(), figure->layer_group);
        view->viewport()->repaint();
        view->MoveToFrame(added); // later slots expect the last frame current
    }

    // the pixel routine on a 20 px white square in a 40 px transparent image, identity transform
    void ApplyLayerEffectsShapesThePixels()
    {
        QImage square(40, 40, QImage::Format_ARGB32_Premultiplied);
        square.fill(Qt::transparent);
        {
            QPainter p(&square);
            p.fillRect(QRect(10, 10, 20, 20), Qt::white);
        }
        const QTransform identity;
        QCOMPARE(ApplyLayerEffects(square, LayerOptions(), identity).pixel(20, 20), square.pixel(20, 20));

        LayerOptions shadow;
        shadow.outer_shadow.enabled = true;
        shadow.outer_shadow.angle = 0; // to the right
        shadow.outer_shadow.distance = 5;
        shadow.outer_shadow.smoothness = 0;
        shadow.outer_shadow.opacity = 1;
        QImage out = ApplyLayerEffects(square, shadow, identity);
        QCOMPARE(qAlpha(out.pixel(32, 20)), 255);
        QCOMPARE(qRed(out.pixel(32, 20)), 0);
        QCOMPARE(qAlpha(out.pixel(37, 20)), 0);
        QCOMPARE(qAlpha(out.pixel(5, 20)), 0);
        // twice the zoom: the same 5 scene units are 10 pixels
        out = ApplyLayerEffects(square, shadow, QTransform::fromScale(2, 2));
        QCOMPARE(qAlpha(out.pixel(37, 20)), 255);

        LayerOptions colorize;
        colorize.colorize.enabled = true;
        colorize.colorize.color = Qt::red;
        out = ApplyLayerEffects(square, colorize, identity);
        QCOMPARE(QColor(out.pixel(20, 20)), QColor(Qt::red));
        QCOMPARE(qAlpha(out.pixel(5, 5)), 0);

        LayerOptions half;
        half.opacity = 0.5;
        out = ApplyLayerEffects(square, half, identity);
        QVERIFY(qAbs(qAlpha(out.pixel(20, 20)) - 128) <= 1);

        LayerOptions outline;
        outline.outline.enabled = true;
        outline.outline.size = 4;
        outline.outline.color = Qt::blue;
        out = ApplyLayerEffects(square, outline, identity);
        QVERIFY(qAlpha(out.pixel(31, 20)) > 0);
        QVERIFY(qBlue(out.pixel(31, 20)) > 0);
        QCOMPARE(qAlpha(out.pixel(37, 20)), 0);
        QCOMPARE(QColor(out.pixel(20, 20)), QColor(Qt::white));

        LayerOptions inner;
        inner.inner_shadow.enabled = true;
        inner.inner_shadow.angle = 90; // down: the top edge darkens
        inner.inner_shadow.distance = 3;
        inner.inner_shadow.smoothness = 0;
        inner.inner_shadow.opacity = 1;
        out = ApplyLayerEffects(square, inner, identity);
        QCOMPARE(qAlpha(out.pixel(20, 11)), 255);
        QVERIFY(qRed(out.pixel(20, 11)) < 50);
        QCOMPARE(QColor(out.pixel(20, 25)), QColor(Qt::white));
        QCOMPARE(qAlpha(out.pixel(20, 8)), 0); // nothing outside the silhouette

        LayerOptions blur;
        blur.blur.enabled = true;
        blur.blur.intensity = 4;
        out = ApplyLayerEffects(square, blur, identity);
        QCOMPARE(qAlpha(out.pixel(20, 20)), 255);           // the middle stays solid
        QVERIFY(qAlpha(out.pixel(31, 20)) > 0);              // the edge spreads out...
        QVERIFY(qAlpha(out.pixel(29, 20)) < 255);            // ...and softens inward
        QCOMPARE(qAlpha(out.pixel(37, 20)), 0);

        // 8 px blocks on a grid through the image origin: block 8..15 holds 6x6 of the square
        LayerOptions pixelate;
        pixelate.pixelate.enabled = true;
        pixelate.pixelate.size = 8;
        out = ApplyLayerEffects(square, pixelate, identity);
        QCOMPARE(out.pixel(8, 8), out.pixel(15, 15));
        QVERIFY(qAbs(qAlpha(out.pixel(8, 8)) - 255 * 36 / 64) <= 1);
        QCOMPARE(qAlpha(out.pixel(20, 20)), 255);            // block 16..23 is all square
        QCOMPARE(qAlpha(out.pixel(7, 7)), 0);
        // the grid follows the scene origin: shifted by 4 px, block 12..19 is now all square
        out = ApplyLayerEffects(square, pixelate, QTransform::fromTranslate(4, 4));
        QCOMPARE(qAlpha(out.pixel(12, 12)), 255);
        QVERIFY(qAlpha(out.pixel(11, 11)) < 255);

        // a wide soft shadow runs at reduced resolution (SoftFactor()): it must still sit where
        // the full-resolution one would. 80 px square at 40..119, shadow shifted 60 px right
        // (100..179) and blurred 24 px: solid deep inside, partial just past its edge, gone beyond
        QImage wide(240, 160, QImage::Format_ARGB32_Premultiplied);
        wide.fill(Qt::transparent);
        {
            QPainter p(&wide);
            p.fillRect(QRect(40, 40, 80, 80), Qt::white);
        }
        LayerOptions soft;
        soft.outer_shadow.enabled = true;
        soft.outer_shadow.angle = 0;
        soft.outer_shadow.distance = 60;
        soft.outer_shadow.smoothness = 24;
        soft.outer_shadow.opacity = 1;
        out = ApplyLayerEffects(wide, soft, identity);
        QVERIFY(qAlpha(out.pixel(150, 80)) >= 245);
        const int edge = qAlpha(out.pixel(184, 80));
        QVERIFY2(edge > 30 && edge < 225, qPrintable(QString::number(edge)));
        QCOMPARE(qAlpha(out.pixel(215, 80)), 0);
        QCOMPARE(QColor(out.pixel(80, 80)), QColor(Qt::white)); // the layer itself untouched

        // a part split into row bands on several threads (BuildPart()) equals the one-piece
        // result exactly: hard-edged glows run at full resolution, so they band the most
        QImage tall(240, 400, QImage::Format_ARGB32_Premultiplied);
        tall.fill(Qt::transparent);
        {
            QPainter p(&tall);
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(QPen(Qt::black, 3));
            for(int i = 0; i < 8; i++)
                p.drawLine(QPointF(120, 200), QPointF(120 + 100 * qCos(i * 0.8), 200 + 180 * qSin(i * 0.8)));
            p.fillRect(QRect(60, 60, 50, 50), Qt::white);
        }
        struct RestoreBands { ~RestoreBands() { layer_effects_max_bands = 8; } } restore_bands;
        for(bool inside : { false, true }){
            LayerOptions glow;
            glow.glow.enabled = true;
            glow.glow.inside = inside;
            glow.glow.smoothness = 2;
            glow.outer_shadow.enabled = true;
            layer_effects_max_bands = 1;
            const QImage one_piece = ApplyLayerEffects(tall, glow, identity);
            layer_effects_max_bands = 8;
            QCOMPARE(ApplyLayerEffects(tall, glow, identity), one_piece);
        }
    }

    // A FREEHAND's layers (record v12) stream and Clone() with every field; the composite in
    // stick_img skips hidden layers and applies masks (a hidden mask still masks); a v11 record
    // loads as one layer holding its image; a mask loop is broken on load.
    void FreehandLayersRoundTrip()
    {
        auto square = [](const QColor &colour, const QRect &painted){
            QImage image(10, 10, QImage::Format_ARGB32); // ARGB32: what a stream reads back
            image.fill(Qt::transparent);
            QPainter p(&image);
            p.fillRect(painted, colour);
            return image;
        };
        StickData source;
        source.stick_type = StickData::FREEHAND;
        source.my_line = QLineF(20, 20, 20, 60);
        source.z = 2;
        FreehandLayer bottom;
        bottom.name = "Bottom";
        bottom.image = square(Qt::red, QRect(0, 0, 10, 10));
        bottom.mask = 2;
        FreehandLayer hidden;
        hidden.name = "Hidden";
        hidden.visible = false;
        hidden.image = square(Qt::green, QRect(0, 0, 10, 10));
        hidden.depth_offset = 1.5;
        FreehandLayer mask;
        mask.name = "Mask";
        mask.visible = false;
        mask.image = square(Qt::black, QRect(0, 0, 5, 10)); // the left half
        source.freehand_layers = { bottom, hidden, mask };
        source.vector_depth_enabled = true;
        source.RebuildFreehandComposite();
        QVERIFY(source.stick_img != nullptr);
        QCOMPARE(source.stick_img->size(), QSize(10, 10));
        QCOMPARE(qAlpha(source.stick_img->pixel(2, 2)), 0);              // cut by the hidden mask
        QCOMPARE(QColor(source.stick_img->pixel(7, 2)), QColor(Qt::red)); // the green layer is hidden
        source.freehand_layers[0].mask_inverted = true;
        source.RebuildFreehandComposite();
        QCOMPARE(QColor(source.stick_img->pixel(2, 2)), QColor(Qt::red));
        QCOMPARE(qAlpha(source.stick_img->pixel(7, 2)), 0);
        QCOMPARE(source.FreehandLayerDepth(1), 3.5);

        QByteArray bytes;
        {
            QDataStream out(&bytes, QIODevice::WriteOnly);
            out << source;
        }
        StickData loaded;
        {
            QDataStream in(&bytes, QIODevice::ReadOnly);
            in >> loaded;
        }
        QCOMPARE(loaded.freehand_layers.size(), 3);
        // written cut to their own pixels (v13): the mask keeps its left half only; the grid stays,
        // since the other layers fill it
        QVERIFY(loaded.freehand_layers == source.CroppedFreehand().layers);
        QCOMPARE(loaded.freehand_layers[2].image.size(), QSize(5, 10));
        QCOMPARE(loaded.freehand_grid, QSize(10, 10));
        QVERIFY(loaded.vector_depth_enabled);
        // no composite in the file: the reader rebuilds the same one from the layers
        QCOMPARE(loaded.stick_img_list.size(), 1);
        QCOMPARE(*loaded.stick_img, *source.stick_img);
        StickData *copy = source.Clone();
        QVERIFY(copy->freehand_layers == source.freehand_layers);
        QCOMPARE(copy->freehand_grid, source.freehand_grid);
        delete copy;

        // a v12 record still stores its composite and its layers as they are, and loads them so
        StickData v12;
        v12.CopyFrom(source);
        v12.version = 12;
        QByteArray v12_bytes;
        {
            QDataStream out(&v12_bytes, QIODevice::WriteOnly);
            out << v12;
        }
        StickData v12_loaded;
        {
            QDataStream in(&v12_bytes, QIODevice::ReadOnly);
            in >> v12_loaded;
            QCOMPARE(in.status(), QDataStream::Ok);
            QVERIFY(in.atEnd());
        }
        QVERIFY(v12_loaded.freehand_layers == source.freehand_layers);
        QCOMPARE(v12_loaded.stick_img_list.size(), 1);
        // a stored image reads back as ARGB32; the pixels (all fully opaque or clear) are the same
        QCOMPARE(v12_loaded.stick_img->convertToFormat(source.stick_img->format()), *source.stick_img);
        QCOMPARE(v12_loaded.freehand_grid, QSize(10, 10));

        // load-time repair: a layer partly off the grid keeps the part inside, one wholly off is
        // emptied (only a corrupt or hand-made file holds either; v12 is written uncropped)
        v12.freehand_layers[1].origin = QPoint(6, 0);
        v12.freehand_layers[2].origin = QPoint(20, 20);
        QByteArray off_bytes;
        {
            QDataStream out(&off_bytes, QIODevice::WriteOnly);
            out << v12;
        }
        StickData off_loaded;
        {
            QDataStream in(&off_bytes, QIODevice::ReadOnly);
            in >> off_loaded;
        }
        QCOMPARE(off_loaded.freehand_layers[1].origin, QPoint(6, 0));
        QCOMPARE(off_loaded.freehand_layers[1].image.size(), QSize(4, 10));
        QVERIFY(off_loaded.freehand_layers[2].image.isNull());

        // a v11 record has no layer list: its image becomes "Layer 1"
        StickData old;
        old.stick_type = StickData::FREEHAND;
        old.my_line = QLineF(20, 20, 20, 60);
        old.version = 11;
        QImage *drawing = new QImage(square(Qt::blue, QRect(2, 2, 3, 3)));
        old.stick_img_list << drawing;
        old.img_name_list << "freehand";
        old.stick_img = drawing;
        QByteArray old_bytes;
        {
            QDataStream out(&old_bytes, QIODevice::WriteOnly);
            out << old;
        }
        StickData old_loaded;
        {
            QDataStream in(&old_bytes, QIODevice::ReadOnly);
            in >> old_loaded;
        }
        QCOMPARE(old_loaded.version, StickData::CURRENT_VERSION);
        QCOMPARE(old_loaded.freehand_layers.size(), 1);
        QCOMPARE(old_loaded.freehand_layers[0].name, QString("Layer 1"));
        QCOMPARE(old_loaded.freehand_layers[0].image, *drawing);

        // 0 -> 2 -> 0 can only come from a corrupt file: one of the two masks goes
        source.freehand_layers[2].mask = 0;
        QByteArray looped;
        {
            QDataStream out(&looped, QIODevice::WriteOnly);
            out << source;
        }
        StickData unlooped;
        {
            QDataStream in(&looped, QIODevice::ReadOnly);
            in >> unlooped;
        }
        for (int i = 0; i < unlooped.freehand_layers.size(); i++)
            if (unlooped.freehand_layers[i].mask >= 0)
                QVERIFY(!MaskChainReaches(unlooped.freehand_layers, unlooped.freehand_layers[i].mask, i));
    }

    // The draw-mode layer edits on the live canvas: new layer above the active one, strokes on the
    // active layer only, visibility, rename, reorder (the active layer follows), draw-local
    // undo/redo of the whole stack, a joint flip, delete (never the last layer), the session
    // as ONE global undo step, every layer cropped to the same rect on exit, and copy/paste into
    // another freehand on another frame where the pixels were painted.
    void FreehandLayerOpsInDrawMode()
    {
        AddFrame();
        view->resize(800, 600);
        StickData *stick = DrawStick(QPointF(100, 100), QPointF(100, 200)); // upright: flips are exact
        stick->stick_type = StickData::FREEHAND;
        // the stack may sit at its MAXUNDO cap, so the session's one step is read as its top command
        auto top_step = [this]{ return view->undo_stack->command(view->undo_stack->index() - 1); };
        const QUndoCommand *before = top_step();
        view->EnterDrawMode(stick, true);
        const QUndoCommand *session = top_step();
        QVERIFY(session != before);
        QCOMPARE(stick->freehand_layers.size(), 1);
        QCOMPARE(view->draw_layer, 0);
        view->draw_brush_size = 10;
        view->draw_brush_hardness = 100;
        auto dab = [this](const QPointF &at){
            QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(at));
            QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(at));
        };
        // a layer's alpha under a scene point, while its stick is the one in draw mode; a layer
        // covers only its own rectangle of the canvas (FreehandLayer::origin), 0 outside it
        auto alpha_at = [this](StickData *s, int layer, const QPointF &scene){
            const FreehandLayer &l = s->freehand_layers[layer];
            const QPoint px = view->SceneToCanvas(scene).toPoint() - l.origin;
            return l.image.valid(px) ? qAlpha(l.image.pixel(px)) : 0;
        };
        const QPointF left(300, 300), right(400, 300);
        dab(left);
        QVERIFY(view->AddFreehandLayer());
        QCOMPARE(stick->freehand_layers.size(), 2);
        QCOMPARE(view->draw_layer, 1);
        QCOMPARE(stick->freehand_layers[1].name, QString("Layer 2"));
        dab(right);
        QVERIFY(alpha_at(stick, 0, left) > 0);
        QCOMPARE(alpha_at(stick, 0, right), 0);
        QVERIFY(alpha_at(stick, 1, right) > 0);
        QCOMPARE(alpha_at(stick, 1, left), 0);
        // one whole canvas per session, the active layer's; the other keeps only its own pixels
        const QSize canvas_size = view->draw_canvas->size();
        QCOMPARE(stick->freehand_layers[1].image.size(), canvas_size);
        QVERIFY(stick->freehand_layers[0].image.width() < canvas_size.width() / 4);
        // the draw-local undo keeps the active layer cut down, and gives the same pixels back
        const QImage painted = *view->draw_canvas;
        view->Undo();                                    // the right dab goes
        QCOMPARE(alpha_at(stick, 1, right), 0);
        view->Redo();
        QCOMPARE(*view->draw_canvas, painted);           // re-expanded pixel for pixel
        QVERIFY(alpha_at(stick, 0, left) > 0);

        view->SetFreehandLayerVisible(0, false);
        QVERIFY(!stick->freehand_layers[0].visible);
        view->RenameFreehandLayer(1, "Top");
        QVERIFY(view->MoveFreehandLayer(1, -1));
        QCOMPARE(stick->freehand_layers[0].name, QString("Top"));
        QCOMPARE(view->draw_layer, 0);                   // the active layer followed its layer
        QVERIFY(!view->MoveFreehandLayer(0, -1));        // already at the bottom
        view->Undo();                                    // draw-local: the move only
        QCOMPARE(stick->freehand_layers[1].name, QString("Top"));
        QCOMPARE(view->draw_layer, 1);
        QCOMPARE(*view->draw_canvas, stick->freehand_layers[1].image);
        view->Redo();
        QCOMPARE(stick->freehand_layers[0].name, QString("Top"));

        // flipped together about their joint box (300..400): the two dabs swap places
        QVERIFY(view->FlipFreehandLayers({ 0, 1 }, true));
        QVERIFY(alpha_at(stick, 0, left) > 0);
        QCOMPARE(alpha_at(stick, 0, right), 0);
        QVERIFY(alpha_at(stick, 1, right) > 0);
        QCOMPARE(alpha_at(stick, 1, left), 0);

        QCOMPARE(view->CopyFreehandLayers({ 0 }), 1);    // "Top", now painted at `left`
        QVERIFY(view->DeleteFreehandLayers({ 0, 1 }));
        QCOMPARE(stick->freehand_layers.size(), 1);      // never the last layer
        QVERIFY(!view->DeleteFreehandLayers({ 0 }));
        view->Undo();
        QCOMPARE(stick->freehand_layers.size(), 2);

        view->ExitDrawMode();
        QCOMPARE(stick->freehand_layers.size(), 2);
        // each layer cut to its own pixels, inside the grid; the composite is the grid
        const QRect grid(QPoint(0, 0), stick->freehand_grid);
        for (const FreehandLayer &layer : stick->freehand_layers)
            QVERIFY(layer.image.isNull() || grid.contains(QRect(layer.origin, layer.image.size())));
        QCOMPARE(stick->stick_img->size(), stick->freehand_grid);
        QVERIFY(stick->freehand_grid.width() < 200); // cropped to the dabs, not the viewport
        QCOMPARE(top_step(), session);                   // the layer edits took no global step

        AddFrame();
        StickData *other = DrawStick(QPointF(500, 100), QPointF(560, 180)); // a turned stick
        other->stick_type = StickData::FREEHAND;
        view->EnterDrawMode(other, false);
        QCOMPARE(view->PasteFreehandLayers(), QString());
        QCOMPARE(other->freehand_layers.size(), 2);
        QCOMPARE(view->draw_layer, 1);
        QCOMPARE(other->freehand_layers[1].name, QString("Top"));
        QVERIFY(alpha_at(other, 1, left) > 0);           // where it was painted
        QCOMPARE(alpha_at(other, 1, right), 0);
        view->ExitDrawMode();
        view->SetTool(NOTOOL);
    }

    // Masks and per-layer depth on the live canvas: a mask cuts (normal and inverted, a hidden
    // mask included), loops, self and unchanged settings are refused, paint() skips hidden layers,
    // and a layer at its own depth gets a helper item in the scene that undo takes away again.
    void FreehandLayerMasksAndDepthRender()
    {
        AddFrame();
        view->resize(800, 600);
        StickData *stick = DrawStick(QPointF(100, 100), QPointF(100, 200));
        stick->stick_type = StickData::FREEHAND;
        view->EnterDrawMode(stick, false);
        // mouse input counts as full pen pressure (2x size): off, so the dab sizes are the set ones
        struct RestorePressure {
            MyView *v;
            ~RestorePressure() { v->draw_pressure_size = true; }
        } restore_pressure{ view };
        view->draw_pressure_size = false;
        auto dab = [this](const QPointF &at){
            QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(at));
            QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(at));
        };
        const QPointF centre(300, 300), ring(316, 300); // ring: inside the big dab, clear of the small one's soft edge
        view->draw_brush_size = 40;
        dab(centre);
        QVERIFY(view->AddFreehandLayer());
        view->draw_brush_size = 16;
        dab(centre);

        QVERIFY(view->SetFreehandLayerMask(0, 1, false));
        QVERIFY(!view->SetFreehandLayerMask(1, 0, false)); // would loop
        QVERIFY(!view->SetFreehandLayerMask(0, 1, false)); // unchanged
        QVERIFY(!view->SetFreehandLayerMask(1, 1, false)); // itself
        view->SetFreehandLayerVisible(1, false);           // a hidden mask still masks
        auto layer_alpha = [this, stick](int layer, const QPointF &scene){
            const QImage image = stick->FreehandLayerImage(layer); // in the layer's own rectangle
            const QPoint px = view->SceneToCanvas(scene).toPoint() - stick->freehand_layers[layer].origin;
            return image.valid(px) ? qAlpha(image.pixel(px)) : 0;
        };
        QCOMPARE(layer_alpha(0, centre), 0);
        QVERIFY(layer_alpha(0, ring) > 0);
        QVERIFY(view->SetFreehandLayerMask(0, 1, true));
        QVERIFY(layer_alpha(0, centre) > 0);
        QCOMPARE(layer_alpha(0, ring), 0);

        // own depth: one helper item per distinct offset, in the stick's scene, gone on undo
        view->SetFreehandDepthEnabled(true);
        view->SetFreehandLayerDepth({ 0 }, stick->z + 2);
        QCOMPARE(stick->view->shape_layers.size(), 1);
        QCOMPARE(stick->view->shape_layers[0]->scene(), stick->view->scene());
        QCOMPARE(stick->view->shape_layers[0]->zValue(), stick->z + 2);
        view->Undo();
        QCOMPARE(stick->view->shape_layers.size(), 0);
        view->Redo();
        QCOMPARE(stick->view->shape_layers.size(), 1);
        view->ResetFreehandLayerDepths();
        QCOMPARE(stick->view->shape_layers.size(), 0);
        view->ExitDrawMode();

        // paint(): the visible, inverted-masked layer shows only inside the (hidden) mask
        QImage shot(800, 600, QImage::Format_ARGB32_Premultiplied);
        shot.fill(Qt::transparent);
        {
            QPainter p(&shot);
            QStyleOptionGraphicsItem option;
            stick->view->paint(&p, &option, nullptr);
        }
        QVERIFY(qAlpha(shot.pixel(centre.toPoint())) > 0);
        QCOMPARE(qAlpha(shot.pixel(ring.toPoint())), 0);
        view->SetTool(NOTOOL);
    }

    // A FREEHAND stick on its own in a throwaway 200x200 scene, white background. The scene (and
    // with it the view) goes before the caller frees the record.
    static QImage RenderFreehand(StickData *stick)
    {
        QGraphicsScene render_scene;
        render_scene.setSceneRect(0, 0, 200, 200);
        render_scene.addItem(new StickGraphicsItem(stick));
        QImage img(200, 200, QImage::Format_ARGB32);
        img.fill(Qt::white);
        QPainter painter(&img);
        render_scene.render(&painter, QRectF(0, 0, 200, 200), QRectF(0, 0, 200, 200));
        painter.end();
        return img;
    }

    // How many pixels of two renders differ by more than a rounding step in some channel.
    static int DifferingPixels(const QImage &a, const QImage &b)
    {
        int count = 0;
        for (int y = 0; y < a.height(); y++)
            for (int x = 0; x < a.width(); x++) {
                const QRgb p = a.pixel(x, y), q = b.pixel(x, y);
                if (qAbs(qRed(p) - qRed(q)) > 8 || qAbs(qGreen(p) - qGreen(q)) > 8
                        || qAbs(qBlue(p) - qBlue(q)) > 8 || qAbs(qAlpha(p) - qAlpha(q)) > 8)
                    count++;
            }
        return count;
    }

    // A freehand layer covers only its own rectangle of the stick's grid (FreehandLayer::origin):
    // small layers at their origins composite and render like the same drawing as full-grid layers,
    // a mask included, normal and inverted, with the mask smaller than the layer it masks (inverted,
    // what the mask does not cover is cleared). The file keeps the origins and is written cut to the
    // painted pixels, with the placement re-solved so the render does not move.
    void FreehandLayerOriginsRenderInPlace()
    {
        auto square = [](QSize size, QRect painted, const QColor &colour){
            QImage image(size, QImage::Format_ARGB32_Premultiplied);
            image.fill(Qt::transparent);
            QPainter p(&image);
            p.fillRect(painted, colour);
            return image;
        };
        // a 40x40 grid: a 20x20 red square at (5,5), masked by a hidden 10x10 black square at (10,10)
        auto make = [square](bool cropped, bool inverted){
            StickData *stick = new StickData();
            stick->stick_type = StickData::FREEHAND;
            stick->my_line = QLineF(100, 60, 100, 140); // length 80: two scene units per grid pixel
            FreehandLayer layer;
            layer.name = "Square";
            layer.mask = 1;
            layer.mask_inverted = inverted;
            FreehandLayer mask;
            mask.name = "Mask";
            mask.visible = false;
            if (cropped) {
                layer.image = square(QSize(20, 20), QRect(0, 0, 20, 20), Qt::red);
                layer.origin = QPoint(5, 5);
                mask.image = square(QSize(10, 10), QRect(0, 0, 10, 10), Qt::black);
                mask.origin = QPoint(10, 10);
            } else {
                layer.image = square(QSize(40, 40), QRect(5, 5, 20, 20), Qt::red);
                mask.image = square(QSize(40, 40), QRect(10, 10, 10, 10), Qt::black);
            }
            stick->freehand_layers = { layer, mask };
            stick->freehand_grid = QSize(40, 40);
            stick->RebuildFreehandComposite();
            return stick;
        };
        for (bool inverted : { false, true }) {
            StickData *full = make(false, inverted);
            StickData *cropped = make(true, inverted);
            QCOMPARE(*cropped->stick_img, *full->stick_img);
            const QImage &composite = *cropped->stick_img;
            QCOMPARE(qAlpha(composite.pixel(15, 15)) > 0, inverted);  // under the mask
            QCOMPARE(qAlpha(composite.pixel(7, 7)) > 0, !inverted);   // outside the mask's square
            const QImage render_full = RenderFreehand(full);
            QVERIFY(DifferingPixels(RenderFreehand(cropped), render_full) <= 160);

            QByteArray bytes;
            {
                QDataStream out(&bytes, QIODevice::WriteOnly);
                out << *cropped;
            }
            StickData loaded;
            {
                QDataStream in(&bytes, QIODevice::ReadOnly);
                in >> loaded;
                QCOMPARE(in.status(), QDataStream::Ok);
                QVERIFY(in.atEnd());
            }
            // the grid shrinks to the painted box (5..24): the square at 0,0, the mask at 5,5
            QCOMPARE(loaded.freehand_grid, QSize(20, 20));
            QCOMPARE(loaded.freehand_layers[0].origin, QPoint(0, 0));
            QCOMPARE(loaded.freehand_layers[1].origin, QPoint(5, 5));
            QVERIFY(DifferingPixels(RenderFreehand(&loaded), render_full) <= 160);
            StickData *clone = cropped->Clone();
            QCOMPARE(clone->freehand_grid, cropped->freehand_grid);
            QVERIFY(clone->freehand_layers == cropped->freehand_layers);
            delete clone;
            delete full;
            delete cropped;
        }
    }

    // StickData::CropFreehandLayers() cuts every layer to its own pixels: two layers far apart no
    // longer pay for the box around both, an empty layer becomes null, the grid becomes the painted
    // box and the drawing does not move on screen.
    void FreehandCropKeepsPixelsInPlace()
    {
        auto layer_with = [](QRect painted, const QColor &colour){
            FreehandLayer layer;
            layer.image = QImage(100, 100, QImage::Format_ARGB32_Premultiplied);
            layer.image.fill(Qt::transparent);
            if (!painted.isEmpty()) {
                QPainter p(&layer.image);
                p.fillRect(painted, colour);
            }
            return layer;
        };
        StickData stick;
        stick.stick_type = StickData::FREEHAND;
        stick.my_line = QLineF(100, 50, 100, 150);
        stick.freehand_layers = { layer_with(QRect(20, 20, 10, 10), Qt::red),
                                  layer_with(QRect(60, 60, 10, 10), Qt::blue),
                                  layer_with(QRect(), Qt::black) };
        stick.freehand_grid = QSize(100, 100);
        stick.RebuildFreehandComposite();
        const QImage before = RenderFreehand(&stick);
        QImage blank(before.size(), before.format());
        blank.fill(Qt::white);
        QVERIFY(DifferingPixels(before, blank) > 0); // something is drawn

        stick.CropFreehandLayers();
        QCOMPARE(stick.freehand_grid, QSize(50, 50));
        QCOMPARE(stick.freehand_layers[0].image.size(), QSize(10, 10));
        QCOMPARE(stick.freehand_layers[0].origin, QPoint(0, 0));
        QCOMPARE(stick.freehand_layers[1].image.size(), QSize(10, 10));
        QCOMPARE(stick.freehand_layers[1].origin, QPoint(40, 40));
        QVERIFY(stick.freehand_layers[2].image.isNull());
        QCOMPARE(stick.stick_img->size(), QSize(50, 50));
        QVERIFY(DifferingPixels(RenderFreehand(&stick), before) <= 80);

        // a second crop finds every layer tight and changes nothing
        const QList<FreehandLayer> tight = stick.freehand_layers;
        const QPointF offset = stick.img_offset;
        stick.CropFreehandLayers();
        QVERIFY(stick.freehand_layers == tight);
        QCOMPARE(stick.img_offset, offset);
    }

    // A save or a library add during a draw session reads the record: FlushDrawSession() makes it
    // match the screen, composite included, and the session goes on. With a lifted pixel float the
    // layer keeps the pixels the canvas lost. Copy commits the float first, so the copy has them,
    // and keeps only the copied layer's own pixels.
    void FlushDrawSessionKeepsCompositeCurrent()
    {
        AddFrame();
        view->resize(800, 600);
        StickData *stick = DrawStick(QPointF(100, 100), QPointF(100, 200));
        stick->stick_type = StickData::FREEHAND;
        view->EnterDrawMode(stick, false);
        view->draw_brush_size = 10;
        view->draw_brush_hardness = 100;
        auto dab = [this](const QPointF &at){
            QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(at));
            QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(at));
        };
        auto alpha_at = [this](const FreehandLayer &layer, const QPointF &scene){
            const QPoint px = view->SceneToCanvas(scene).toPoint() - layer.origin;
            return layer.image.valid(px) ? qAlpha(layer.image.pixel(px)) : 0;
        };
        const QPointF left(300, 300), right(400, 300);
        dab(left);
        QVERIFY(view->AddFreehandLayer());
        dab(right);
        view->FlushDrawSession();
        QVERIFY(view->draw_mode);
        StickData *expected = stick->Clone();
        expected->RebuildFreehandComposite();
        QCOMPARE(*stick->stick_img, *expected->stick_img);
        delete expected;
        QVERIFY(qAlpha(stick->stick_img->pixel(view->SceneToCanvas(left).toPoint())) > 0);
        QVERIFY(qAlpha(stick->stick_img->pixel(view->SceneToCanvas(right).toPoint())) > 0);

        // lift the active layer's pixels and move them away: the canvas has a hole where they were
        view->SetDrawTool(MyView::DT_TRANSFORM);
        const QPointF far = right + QPointF(0, 150);
        QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(far));
        QTest::mouseMove(view->viewport(), view->mapFromScene(far + QPointF(20, 0)));
        QTest::mouseMove(view->viewport(), view->mapFromScene(far + QPointF(40, 0)));
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(far + QPointF(40, 0)));
        QVERIFY(view->draw_float_active);
        QCOMPARE(qAlpha(view->draw_canvas->pixel(view->SceneToCanvas(right).toPoint())), 0);
        view->FlushDrawSession();
        QVERIFY(alpha_at(stick->freehand_layers[view->draw_layer], right) > 0); // the layer kept them
        QVERIFY(view->draw_float_active);                                         // the move is still open

        QCOMPARE(view->CopyFreehandLayers({ view->draw_layer }), 1);
        QVERIFY(!view->draw_float_active);
        QVERIFY(!view->freehand_clipboard[0].image.isNull());
        QVERIFY(view->freehand_clipboard[0].image.width() < view->draw_canvas->width() / 4);
        view->ExitDrawMode();
        view->SetTool(NOTOOL);
    }

    // Switching layer options off un-parents the figure's views from their group; a view's
    // SyncShapeLayers() then may delete a sibling depth item (here: an offset changed with no
    // Refresh()). The group must not touch that item afterwards, and the remaining items end up
    // top-level in the scene.
    void DisablingLayerOptionsKeepsShapeLayersAlive()
    {
        AddFrame();
        StickData *a = AddVectorStick(QPointF(200, 100), QPointF(200, 200),
                                      { SquareShape(QPointF(-0.5, 0), 1.0, QBrush(Qt::gray)),
                                        SquareShape(QPointF(0, 0.5), 0.3, QBrush(Qt::darkGray)) });
        a->vector_depth_enabled = true;
        a->vector_shapes[0].depth_offset = 1;
        a->vector_shapes[1].depth_offset = 2;
        a->view->Refresh(0);
        QCOMPARE(a->view->shape_layers.size(), 2);
        StickFigure *figure = CurrentStickFigure();
        figure->layer_options.outline.enabled = true;
        CurrentFrame()->SyncLayerEffects();
        QVERIFY(figure->layer_group != nullptr);
        QVERIFY(a->view->parentItem() == figure->layer_group);
        for (VectorShapeLayerItem *layer : a->view->shape_layers)
            QVERIFY(layer->parentItem() == figure->layer_group);

        a->vector_shapes[1].depth_offset = 0; // no Refresh(): the offset-2 item is now unused
        figure->layer_options = LayerOptions();
        CurrentFrame()->SyncLayerEffects();
        QVERIFY(figure->layer_group == nullptr);
        QCOMPARE(a->view->shape_layers.size(), 1);
        QCOMPARE(a->view->shape_layers[0]->depth_offset, 1.0);
        QVERIFY(a->view->shape_layers[0]->parentItem() == nullptr);
        QCOMPARE(a->view->shape_layers[0]->scene(), a->view->scene());
    }

    // The per-view mask caches drop an entry when its layer or shape stops being masked or is
    // deleted, instead of keeping the image until the view leaves its scene.
    void MaskCachesDropStaleEntries()
    {
        StickData stick;
        stick.stick_type = StickData::FREEHAND;
        stick.my_line = QLineF(100, 60, 100, 140);
        FreehandLayer mask;
        mask.image = QImage(10, 10, QImage::Format_ARGB32_Premultiplied);
        mask.image.fill(Qt::black);
        mask.visible = false;
        FreehandLayer layer;
        layer.image = QImage(20, 20, QImage::Format_ARGB32_Premultiplied);
        layer.image.fill(Qt::red);
        layer.mask = 0;
        stick.freehand_layers = { mask, layer };
        stick.RebuildFreehandComposite();
        StickData vector;
        vector.stick_type = StickData::VECTOR;
        vector.my_line = QLineF(100, 60, 100, 140);
        vector.vector_shapes << SquareShape(QPointF(-0.5, 0), 1.0, QBrush(Qt::black))
                             << SquareShape(QPointF(-0.25, 0.25), 0.5, QBrush(Qt::red));
        vector.vector_shapes[1].mask = 0;
        // declared after the records: on any early return the scene and its views go first
        QGraphicsScene render_scene;
        render_scene.setSceneRect(0, 0, 200, 200);
        StickGraphicsItem *item = new StickGraphicsItem(&stick);
        render_scene.addItem(item);
        auto paint = [&render_scene]{
            QImage img(200, 200, QImage::Format_ARGB32);
            QPainter painter(&img);
            render_scene.render(&painter, QRectF(0, 0, 200, 200), QRectF(0, 0, 200, 200));
        };
        paint();
        QVERIFY(item->masked_layer_cache.contains(1));
        stick.freehand_layers[1].mask = FreehandLayer::NO_MASK;
        paint();
        QVERIFY(!item->masked_layer_cache.contains(1)); // unmasked: its image is not kept
        stick.freehand_layers[1].mask = 0;
        paint();
        QVERIFY(item->masked_layer_cache.contains(1));
        stick.freehand_layers.removeLast();             // the masked layer is deleted
        paint();
        QVERIFY(item->masked_layer_cache.isEmpty());

        // the vector cache, likewise
        StickGraphicsItem *vector_item = new StickGraphicsItem(&vector);
        render_scene.addItem(vector_item);
        paint();
        QVERIFY(vector_item->masked_cache.contains(1));
        vector.vector_shapes[1].mask = VectorShape::NO_MASK;
        paint();
        QVERIFY(!vector_item->masked_cache.contains(1));
        vector.vector_shapes[1].mask = 0;
        paint();
        QVERIFY(vector_item->masked_cache.contains(1));
        vector.vector_shapes.removeLast();
        paint();
        QVERIFY(vector_item->masked_cache.isEmpty());
        render_scene.clear(); // the views go before the records they read
    }

    // ---- Memory benchmarks (print BENCH lines, assert nothing about absolute sizes: they depend on
    // the viewport). Run on two commits and compare: tst_characterization MemBenchFreehand MemBenchVector.
    // Process memory is Windows-only (0 elsewhere); the data and cache byte counts are portable.
    static qint64 BenchPrivateBytes()
    {
#ifdef Q_OS_WIN
        BenchPMC pmc{};
        pmc.cb = sizeof(pmc);
        K32GetProcessMemoryInfo(reinterpret_cast<void *>(-1), &pmc, sizeof(pmc)); // -1: the current process
        return qint64(pmc.PrivateUsage);
#else
        return 0;
#endif
    }

    static qint64 BenchDistinctBytes(const QList<const QImage *> &images)
    {
        QSet<qint64> seen;
        qint64 total = 0;
        for (const QImage *image : images)
            if (!image->isNull() && !seen.contains(image->cacheKey())) {
                seen.insert(image->cacheKey());
                total += image->sizeInBytes();
            }
        return total;
    }

    void MemBenchFreehand()
    {
        AddFrame();
        view->resize(1920, 1080);
        StickData *stick = DrawStick(QPointF(100, 100), QPointF(100, 200));
        stick->stick_type = StickData::FREEHAND;
        qint64 base = BenchPrivateBytes(), peak = base;
        auto sample = [&]{ peak = qMax(peak, BenchPrivateBytes()); };
        view->EnterDrawMode(stick, false);
        sample();
        view->draw_brush_size = 30;
        view->draw_brush_hardness = 100;
        auto dab = [this](const QPointF &at){
            QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(at));
            QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(at));
        };
        const int layers = 5;
        for (int l = 0; l < layers; l++) {
            if (l > 0) {
                view->AddFreehandLayer();
                sample();
            }
            for (int k = 0; k < 3; k++) {
                dab(QPointF(150 + l * 120 + k * 40, 250 + k * 60));
                sample();
            }
        }
        for (int k = 0; k < 12; k++) { // a stroke history for the draw-local undo
            dab(QPointF(200 + k * 30, 600));
            sample();
        }
        auto data_bytes = [stick]{
            QList<const QImage *> all;
            for (const FreehandLayer &layer : stick->freehand_layers)
                all << &layer.image;
            if (stick->stick_img)
                all << stick->stick_img;
            return BenchDistinctBytes(all);
        };
        auto file_bytes = [stick]{
            QByteArray bytes;
            QDataStream out(&bytes, QIODevice::WriteOnly);
            out << *stick;
            return qint64(bytes.size());
        };
        const qint64 session_data = data_bytes(), session_proc = BenchPrivateBytes(), session_file = file_bytes();
        view->ExitDrawMode();
        sample();
        const qint64 after_data = data_bytes(), after_proc = BenchPrivateBytes(), after_file = file_bytes();
        const qint64 kb = 1024;
        QWARN(qPrintable(QString("BENCH freehand %1 layers: SESSION data=%2 KB proc=+%3 KB peak=+%4 KB file=%5 KB | AFTER EXIT data=%6 KB proc=+%7 KB file=%8 KB")
                         .arg(layers).arg(session_data / kb).arg((session_proc - base) / kb).arg((peak - base) / kb)
                         .arg(session_file / kb).arg(after_data / kb).arg((after_proc - base) / kb).arg(after_file / kb)));
        view->SetTool(NOTOOL);
    }

    void MemBenchVector()
    {
        StickData v;
        v.stick_type = StickData::VECTOR;
        v.my_line = QLineF(960, 150, 960, 900);
        v.img_angle = 0;
        for (int i = 0; i < 8; i++) {
            v.vector_shapes << SquareShape(QPointF(-0.5 + i * 0.03, 0.03 * i), 0.7, QBrush(QColor(30 * i, 200 - 20 * i, 90)));
            if (i % 2 == 1)
                v.vector_shapes[i].mask = i - 1;
        }
        QGraphicsScene render_scene;
        render_scene.setSceneRect(0, 0, 1920, 1080);
        StickGraphicsItem *item = new StickGraphicsItem(&v);
        render_scene.addItem(item);
        auto paint = [&render_scene]{
            QImage img(1920, 1080, QImage::Format_ARGB32);
            QPainter painter(&img);
            render_scene.render(&painter, QRectF(0, 0, 1920, 1080), QRectF(0, 0, 1920, 1080));
        };
        auto cache_bytes = [item]{
            qint64 total = 0;
            for (auto it = item->masked_cache.cbegin(); it != item->masked_cache.cend(); ++it)
                total += it->image.sizeInBytes();
            return total;
        };
        paint();
        const qint64 masked = cache_bytes();
        const int masked_entries = item->masked_cache.size();
        for (VectorShape &shape : v.vector_shapes)
            shape.mask = VectorShape::NO_MASK;
        paint();
        const qint64 unmasked = cache_bytes();
        const int unmasked_entries = item->masked_cache.size();
        const qint64 kb = 1024;
        QWARN(qPrintable(QString("BENCH vector 8 shapes (4 masked): mask cache %1 KB in %2 entries | after unmasking all: %3 KB in %4 entries")
                         .arg(masked / kb).arg(masked_entries).arg(unmasked / kb).arg(unmasked_entries)));
        render_scene.clear();
    }

    // A Linux install seeds its bundled content into the user's folder at startup
    // (SeedBundledContent(), Widget::CreatePaths()) with SAM.iss's rules: the user's own files
    // are never replaced, credits/license *.txt always are, .gitkeep is skipped, and it runs
    // once per version, so a deleted pack stays deleted until the next upgrade.
    void BundledContentSeedsLikeTheWindowsInstaller()
    {
        QTemporaryDir bundled, user;
        QVERIFY(bundled.isValid() && user.isValid());
        auto write = [](const QString &path, const QByteArray &bytes){
            QDir().mkpath(QFileInfo(path).path());
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(bytes);
        };
        auto read = [](const QString &path){
            QFile file(path);
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        };
        const QString from = bundled.path(), to = user.path();
        write(from + "/Brushes/Pack.mbrush", "shipped");
        write(from + "/Brushes/credits.txt", "new credits");
        write(from + "/myPatterns/Kenney/tile.png", "pattern");
        write(from + "/Libraries/.gitkeep", "");
        write(to + "/Brushes/Pack.mbrush", "edited by the user");
        write(to + "/Brushes/credits.txt", "old credits");

        QCOMPARE(SeedBundledContent(from, to, "1.0"), 2);
        QCOMPARE(read(to + "/Brushes/Pack.mbrush"), QByteArray("edited by the user"));
        QCOMPARE(read(to + "/Brushes/credits.txt"), QByteArray("new credits"));
        QCOMPARE(read(to + "/myPatterns/Kenney/tile.png"), QByteArray("pattern"));
        QVERIFY(!QFile::exists(to + "/Libraries/.gitkeep"));

        QVERIFY(QFile::remove(to + "/myPatterns/Kenney/tile.png"));
        QCOMPARE(SeedBundledContent(from, to, "1.0"), 0); // same version: nothing comes back
        QVERIFY(!QFile::exists(to + "/myPatterns/Kenney/tile.png"));
        QCOMPARE(SeedBundledContent(from, to, "1.1"), 2); // an upgrade seeds again
        QVERIFY(QFile::exists(to + "/myPatterns/Kenney/tile.png"));

        QCOMPARE(SeedBundledContent(from + "/missing", to, "1.2"), 0);
    }

    // Several shipped licenses require their notice to travel with every binary copy, and the
    // app shows them from its resources (MyMainWindow::ShowNotices()). So every license text in
    // LICENSES/ must be compiled into exactly one qrc (myres.qrc for all builds, windows.qrc or
    // linux.qrc for the runtime each platform ships), and every LICENSES/ path that NOTICE.md
    // links or installer/linux/bundled-libs-covered names must exist.
    void EveryLicenseTextIsCompiledInAndLinked()
    {
        const QString repo = QStringLiteral(TESTS_SOURCE_DIR "/..");
        auto read = [](const QString &path){
            QFile file(path);
            return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
        };
        auto matches = [](const QString &text, const QString &pattern){
            QStringList found;
            QRegularExpressionMatchIterator it = QRegularExpression(pattern, QRegularExpression::MultilineOption).globalMatch(text);
            while(it.hasNext())
                found << it.next().captured(1);
            return found;
        };
        const QStringList on_disk = QDir(repo + "/LICENSES").entryList({"*.txt"}, QDir::Files);
        QVERIFY(!on_disk.isEmpty());

        QStringList compiled;
        for(const QString &qrc : {"myres.qrc", "resources/windows.qrc", "resources/linux.qrc"})
            // plain literals, not raw strings: moc's lexer chokes on a quote inside R"(...)"
            // and silently drops the whole class (no vtable, link error)
            compiled += matches(read(repo + "/" + qrc), "<file(?: alias=\"|>)LICENSES/([^\"<]+)");
        for(const QString &name : on_disk)
            QVERIFY2(compiled.count(name) == 1, qPrintable(name + " must be in exactly one qrc"));
        QCOMPARE(compiled.size(), on_disk.size());

        const QStringList linked = matches(read(repo + "/NOTICE.md"), "\\]\\(LICENSES/([^)]+)\\)");
        for(const QString &name : linked)
            QVERIFY2(on_disk.contains(name), qPrintable("NOTICE.md links missing LICENSES/" + name));
        for(const QString &name : on_disk)
            QVERIFY2(linked.contains(name), qPrintable("NOTICE.md does not link LICENSES/" + name));

        const QStringList covered = matches(read(repo + "/installer/linux/bundled-libs-covered"),
                                            "^[^#\\s]\\S*\\s+LICENSES/(\\S+)");
        QVERIFY(!covered.isEmpty());
        for(const QString &name : covered)
            QVERIFY2(on_disk.contains(name), qPrintable("bundled-libs-covered names missing LICENSES/" + name));
    }

    // ---------------------------------------------------------------- variations (variations.h) --

private:
    /// @brief A stick of @p type with just enough content to be drawn: what each type needs.
    static void FillStickOfType(StickData &stick, int type)
    {
        stick.stick_type = type;
        stick.my_line = QLineF(10, 10, 10, 60);
        QImage picture(8, 8, QImage::Format_ARGB32_Premultiplied);
        picture.fill(Qt::red);
        switch(type){
        case StickData::IMAGE:
            stick.SetSingleImage(picture, "red");
            break;
        case StickData::FREEHAND: {
            FreehandLayer layer;
            layer.image = picture;
            layer.name = "layer";
            stick.freehand_layers << layer;
            stick.freehand_grid = picture.size();
            stick.RebuildFreehandComposite();
            break;
        }
        case StickData::POLYGON:
            stick.polygon_points = { QPointF(0, 0), QPointF(0.25, 0.5), QPointF(0, 1) };
            break;
        case StickData::MULTILINE:
            stick.vertex_widths << 2 << 2;
            stick.vertex_curvatures << 0 << 0;
            break;
        case StickData::TEXT:
            stick.text = "variation";
            break;
        case StickData::VECTOR:
            stick.vector_shapes << SquareShape(QPointF(0, 0), 0.5, QBrush(Qt::red));
            break;
        default:
            break;
        }
    }

private slots:
    // Every type keeps its variations through a save/load: names, the shown index, each
    // snapshot's type and content, and its line, which is what Apply puts back
    void StickVariationsRoundTripEveryType()
    {
        const QList<int> types = { StickData::LINE, StickData::CIRCLE, StickData::IMAGE, StickData::RECT,
                                   StickData::TRAPEZOID, StickData::TAPER, StickData::POLYGON,
                                   StickData::MULTILINE, StickData::FREEHAND, StickData::TEXT,
                                   StickData::VECTOR };
        for(int type : types){
            StickData stick;
            FillStickOfType(stick, type);
            QCOMPARE(stick.variations.Count(), 1); // born with one, implicit
            QCOMPARE(AddVariation(stick, "long blue"), 1);
            stick.pen.setColor(Qt::blue);
            stick.my_line.setP2(QPointF(10, 110)); // the second variation is twice as long

            QByteArray bytes;
            {
                QDataStream out(&bytes, QIODevice::WriteOnly);
                out << stick;
            }
            StickData loaded;
            {
                QDataStream in(&bytes, QIODevice::ReadOnly);
                in >> loaded;
                QCOMPARE(in.status(), QDataStream::Ok);
                QVERIFY(in.atEnd());
            }
            QCOMPARE(loaded.variations.names, QStringList({"Variation 1", "long blue"}));
            QCOMPARE(loaded.variations.Active(), 1);
            QVERIFY(loaded.variations.snapshots[0] != nullptr);
            QVERIFY(loaded.variations.snapshots[1] == nullptr);
            QCOMPARE(loaded.variations.snapshots[0]->stick_type, type);
            QVERIFY(loaded.variations.snapshots[0]->variations.names.isEmpty()); // never nested
            QCOMPARE(loaded.pen.color(), QColor(Qt::blue));
            QCOMPARE(loaded.my_line.length(), 100.0);

            QVERIFY(ApplyVariation(loaded, 0));
            QCOMPARE(loaded.stick_type, type);
            QVERIFY(loaded.pen.color() != QColor(Qt::blue));
            QCOMPARE(loaded.my_line.p1(), QPointF(10, 10));
            QVERIFY(QLineF(loaded.my_line.p2(), QPointF(10, 60)).length() < 1e-6);
            if(type == StickData::IMAGE || type == StickData::FREEHAND){
                QCOMPARE(loaded.stick_img_list.size(), 1);
                QVERIFY(loaded.stick_img != nullptr);
            }
            if(type == StickData::VECTOR)
                QCOMPARE(loaded.vector_shapes.size(), 1);
            if(type == StickData::TEXT)
                QCOMPARE(loaded.text, QString("variation"));
            QVERIFY(ApplyVariation(loaded, 1));
            QCOMPARE(loaded.pen.color(), QColor(Qt::blue));
            QVERIFY(qAbs(loaded.my_line.length() - 100.0) < 1e-6);
        }
    }

    // A layer's variations are whole stick trees: they survive a library file (FrameData of
    // StickFigureData) and land on the master's CURRENT origin and z base when applied
    void FigureVariationsRoundTripAndLibrary()
    {
        StickFigureData figure;
        StickData *master = new StickData();
        master->my_line = QLineF(100, 100, 100, 150);
        master->z = 3;
        figure.stick_list << master;
        figure.master_stick = master;
        figure.current_stick = master;
        QCOMPARE(AddVariation(figure, "two sticks"), 1);
        StickData *child = new StickData();
        child->my_line = QLineF(100, 150, 130, 150);
        child->z = 3.01;
        child->parent = master;
        master->children << child;
        figure.stick_list << child;

        FrameData library;
        library.stick_figures << figure.Clone();
        QByteArray bytes;
        {
            QDataStream out(&bytes, QIODevice::WriteOnly);
            out << library;
        }
        FrameData loaded;
        {
            QDataStream in(&bytes, QIODevice::ReadOnly);
            in >> loaded;
            QCOMPARE(in.status(), QDataStream::Ok);
        }
        QCOMPARE(loaded.stick_figures.size(), 1);
        StickFigureData *read = loaded.stick_figures[0];
        QCOMPARE(read->variations.names, QStringList({"Variation 1", "two sticks"}));
        QCOMPARE(read->variations.Active(), 1);
        QCOMPARE(read->stick_list.size(), 2);
        QCOMPARE(read->variations.snapshots[0]->stick_list.size(), 1);

        // the figure moved and went deeper since: the one-stick variation follows it
        for(StickData *stick : read->stick_list){
            stick->my_line.translate(50, 20);
            stick->z += 2;
        }
        QVERIFY(ApplyVariation(*read, 0));
        QCOMPARE(read->stick_list.size(), 1);
        QCOMPARE(read->master_stick, read->stick_list[0]);
        QCOMPARE(read->master_stick->my_line, QLineF(150, 120, 150, 170));
        QCOMPARE(read->master_stick->z, 5.0);
        QVERIFY(ApplyVariation(*read, 1));
        QCOMPARE(read->stick_list.size(), 2);
        QCOMPARE(read->stick_list[1]->parent, read->master_stick);
        QVERIFY(read->master_stick->children.contains(read->stick_list[1]));
        QCOMPARE(read->stick_list[1]->my_line, QLineF(150, 170, 180, 170));
    }

    // An IMAGE saved before v15 could switch between several images: they load as variations,
    // named after their files, the displayed one shown
    void LegacyMultiImageStickLoadsAsVariations()
    {
        StickFigureData figure;
        figure.version = 2; // the last figure format without variations
        StickData *stick = new StickData();
        stick->version = 14;
        stick->stick_type = StickData::IMAGE;
        stick->my_line = QLineF(0, 0, 0, 40);
        const QList<QColor> colors = { Qt::red, Qt::blue, Qt::green };
        for(const QColor &color : colors){
            QImage *image = new QImage(4, 4, QImage::Format_ARGB32);
            image->fill(color);
            stick->stick_img_list << image;
        }
        stick->img_name_list << "red.png" << "blue.png" << "green.png";
        stick->stick_img = stick->stick_img_list[1];
        figure.stick_list << stick;
        figure.master_stick = stick;
        figure.current_stick = stick;

        QByteArray bytes;
        {
            QDataStream out(&bytes, QIODevice::WriteOnly);
            out << figure;
        }
        StickFigureData loaded;
        {
            QDataStream in(&bytes, QIODevice::ReadOnly);
            in >> loaded;
            QCOMPARE(in.status(), QDataStream::Ok);
        }
        StickData *read = loaded.stick_list[0];
        QCOMPARE(read->stick_img_list.size(), 1);
        QCOMPARE(read->stick_img->pixelColor(0, 0), QColor(Qt::blue));
        QCOMPARE(read->variations.names, QStringList({"red.png", "blue.png", "green.png"}));
        QCOMPARE(read->variations.Active(), 1);
        QCOMPARE(read->variations.snapshots[0]->stick_img_list.size(), 1);
        QCOMPARE(read->variations.snapshots[0]->stick_img->pixelColor(0, 0), QColor(Qt::red));
        QVERIFY(ApplyVariation(*read, 2));
        QCOMPARE(read->stick_img_list.size(), 1);
        QCOMPARE(read->stick_img->pixelColor(0, 0), QColor(Qt::green));
        QCOMPARE(read->my_line, QLineF(0, 0, 0, 40));
    }

    // Applying a stick variation keeps P1 (where the stick hangs) and the placing fields, moves
    // P2 with its line measured from the PARENT's direction, and carries what hangs from P2 along
    // (a stepchild chain hangs from P1 and stays)
    void ApplyStickVariationMovesItsBranch()
    {
        StickFigureData figure;
        auto add = [&](QLineF line, StickData *parent, bool stepchild){
            StickData *stick = new StickData();
            stick->my_line = line;
            stick->parent = parent;
            stick->stepchild = stepchild;
            for(StickData *ancestor = parent; ancestor != nullptr; ancestor = ancestor->parent)
                ancestor->children << stick;
            figure.stick_list << stick;
            return stick;
        };
        StickData *master = add(QLineF(0, 0, 0, 100), nullptr, false);
        StickData *arm = add(QLineF(0, 100, 0, 150), master, false);
        StickData *hand = add(QLineF(0, 150, 0, 200), arm, false);
        StickData *side = add(QLineF(0, 100, 30, 100), arm, true);
        figure.master_stick = master;

        AddVariation(*arm, "long circle");
        arm->my_line = QLineF(0, 100, 0, 200);
        arm->stick_type = StickData::CIRCLE;
        arm->z = 9;
        arm->order = 7;

        QVERIFY(ApplyVariation(*arm, 0));
        QCOMPARE(arm->stick_type, qint32(StickData::LINE));
        QCOMPARE(arm->my_line.p1(), QPointF(0, 100));
        QVERIFY(QLineF(arm->my_line.p2(), QPointF(0, 150)).length() < 1e-6);
        QCOMPARE(arm->z, 9.0);          // kept: depth is the frame's, not the variation's
        QCOMPARE(arm->order, qint32(7));
        QCOMPARE(arm->parent, master);
        QVERIFY(QLineF(hand->my_line.p1(), QPointF(0, 100)).length() < 1e-6); // moved by -50 with P2
        QCOMPARE(side->my_line, QLineF(0, 100, 30, 100));                       // hangs from P1: stays

        // the parent turns a quarter: the variation's line turns with it
        master->my_line = QLineF(0, 0, 100, 0);
        arm->my_line = QLineF(100, 0, 100, 50);
        QVERIFY(ApplyVariation(*arm, 1));
        QCOMPARE(arm->stick_type, qint32(StickData::CIRCLE));
        QCOMPARE(arm->my_line.p1(), QPointF(100, 0));
        QVERIFY(QLineF(arm->my_line.p2(), QPointF(200, 0)).length() < 1e-6);
    }

    // A figure variation with another stick count must leave the frame's draw order a clean
    // permutation, with the figure's sticks where its old ones were
    void ApplyFigureVariationInFrameKeepsOrder()
    {
        FrameData frame;
        StickFigureData *first = new StickFigureData();
        StickFigureData *second = new StickFigureData();
        StickData *first_master = new StickData();
        first_master->my_line = QLineF(0, 0, 0, 50);
        first->stick_list << first_master;
        first->master_stick = first_master;
        StickData *second_master = new StickData();
        second_master->my_line = QLineF(200, 0, 200, 50);
        second->stick_list << second_master;
        second->master_stick = second_master;
        frame.stick_figures << first << second;
        frame.total_sticks << first_master << second_master;

        QVERIFY(EditFigureInFrame(frame, 0, [](StickFigureData &figure){
            AddVariation(figure);
            StickData *child = new StickData();
            child->my_line = QLineF(0, 50, 20, 50);
            child->parent = figure.master_stick;
            figure.master_stick->children << child;
            figure.stick_list << child;
        }));
        QCOMPARE(frame.total_sticks.size(), 3);
        QCOMPARE(frame.total_sticks[2], second_master);

        QVERIFY(EditFigureInFrame(frame, 0, [](StickFigureData &figure){ ApplyVariation(figure, 0); }));
        QCOMPARE(first->stick_list.size(), 1);
        QCOMPARE(frame.total_sticks.size(), 2);
        QCOMPARE(frame.total_sticks[0], first->stick_list[0]);
        QCOMPARE(frame.total_sticks[1], second_master);
        QCOMPARE(frame.num_of_items, qint32(2));
        for(int i = 0; i < frame.total_sticks.size(); i++)
            QCOMPARE(frame.total_sticks[i]->order, qint32(i));
        QVERIFY(!EditFigureInFrame(frame, 5, [](StickFigureData &){}));
    }

    // Add, duplicate, rename, remove: names, the shown index, and never fewer than one
    void VariationListSemantics()
    {
        StickData stick;
        stick.my_line = QLineF(0, 0, 0, 10);
        QCOMPARE(stick.variations.Count(), 1);
        QCOMPARE(stick.variations.Name(0), QString("Variation 1"));
        QVERIFY(!RemoveVariation(stick, 0)); // the last one: the caller deletes the stick

        QCOMPARE(AddVariation(stick), 1);
        QCOMPARE(AddVariation(stick), 2);
        QCOMPARE(stick.variations.names, QStringList({"Variation 1", "Variation 2", "Variation 3"}));
        RenameVariation(stick, 0, "base");
        stick.pen.setColor(Qt::green); // variation 2 (shown) is the green one

        QCOMPARE(DuplicateVariation(stick, 0), 1); // an inactive one: the copy is shown
        QCOMPARE(stick.variations.names, QStringList({"base", "base copy", "Variation 2", "Variation 3"}));
        QCOMPARE(stick.variations.Active(), 1);
        QVERIFY(stick.pen.color() != QColor(Qt::green));
        QCOMPARE(DuplicateVariation(stick, 1), 2); // the shown one: its copy is shown
        QCOMPARE(stick.variations.Active(), 2);

        QVERIFY(ApplyVariation(stick, 4));
        QCOMPARE(stick.pen.color(), QColor(Qt::green));
        QVERIFY(!ApplyVariation(stick, 4)); // already shown
        QVERIFY(!ApplyVariation(stick, 9));
        QVERIFY(RemoveVariation(stick, 4)); // the shown one: its neighbour is shown first
        QCOMPARE(stick.variations.Active(), 3);
        while(stick.variations.Count() > 1)
            QVERIFY(RemoveVariation(stick, 0));
        QVERIFY(!RemoveVariation(stick, 0));
        QCOMPARE(stick.variations.Count(), 1);
        QVERIFY(stick.variations.snapshots[stick.variations.Active()] == nullptr);
    }

    // Copies own their snapshots: undo, copy/paste and the library never share one
    void CloneDoesNotShareVariations()
    {
        StickData stick;
        stick.my_line = QLineF(0, 0, 0, 10);
        AddVariation(stick);
        StickData *copy = stick.Clone();
        QVERIFY(copy->variations.snapshots[0] != nullptr);
        QVERIFY(copy->variations.snapshots[0] != stick.variations.snapshots[0]);
        copy->variations.snapshots[0]->pen.setColor(Qt::magenta);
        QVERIFY(stick.variations.snapshots[0]->pen.color() != QColor(Qt::magenta));
        delete copy;

        StickFigureData figure;
        StickData *master = new StickData();
        figure.stick_list << master;
        figure.master_stick = master;
        AddVariation(*master);
        AddVariation(figure);
        StickFigureData *figure_copy = figure.Clone();
        QVERIFY(figure_copy->variations.snapshots[0] != figure.variations.snapshots[0]);
        QVERIFY(figure_copy->variations.snapshots[0]->stick_list[0] != figure.variations.snapshots[0]->stick_list[0]);
        QVERIFY(figure_copy->stick_list[0]->variations.snapshots[0] != master->variations.snapshots[0]);
        delete figure_copy;
    }

    // The live path: an edit rebuilds the frame from data as ONE undo step, the rebuilt stick
    // stays current, and the frame's lists stay consistent
    void EditVariationsIsOneUndoStep()
    {
        AddFrame();
        DrawStick(QPointF(300, 300), QPointF(300, 350));
        DrawStick(QPointF(300, 350), QPointF(330, 350));
        // the stack is at its MAXUNDO limit by now, so its index does not grow: one step is
        // proven by ONE undo() bringing the previous list back, below
        QVERIFY(view->EditStickVariations([](StickData &data){ AddVariation(data, "edited"); }));
        StickData *current = view->SingleSelectedStick();
        QVERIFY(current != nullptr);
        QCOMPARE(current->variations.names, QStringList({"Variation 1", "edited"}));
        QVERIFY(current->view != nullptr);

        view->undo_stack->undo();
        QCOMPARE(CurrentStickFigure()->current_stick->variations.Count(), 1);
        view->undo_stack->redo();
        QCOMPARE(CurrentStickFigure()->current_stick->variations.Count(), 2);

        view->DeleteStickVariation(1);
        QCOMPARE(CurrentStickFigure()->current_stick->variations.Count(), 1);

        QVERIFY(view->EditVariations(CurrentStickFigure(), [](StickFigureData &data){ AddVariation(data); }));
        QCOMPARE(CurrentStickFigure()->variations.Count(), 2);
        QVERIFY(view->EditVariations(CurrentStickFigure(), [](StickFigureData &data){
            StickData *last = data.stick_list.last(); // drop the child: variation 2 has one stick
            data.stick_list.removeAll(last);
            data.master_stick->children.removeAll(last);
            if(data.current_stick == last)
                data.current_stick = data.master_stick;
            delete last;
        }));
        QVERIFY(view->EditVariations(CurrentStickFigure(), [](StickFigureData &data){ ApplyVariation(data, 0); }));
        QCOMPARE(CurrentStickFigure()->stick_list.size(), 2);
        int sticks = 0;
        for(StickFigure *figure : CurrentFrame()->stick_figures)
            sticks += figure->stick_list.size();
        QCOMPARE(CurrentFrame()->total_sticks.size(), sticks);
        for(StickData *stick : CurrentFrame()->total_sticks)
            QVERIFY(stick->view != nullptr);
    }

    // Splitting: a chopped stick's two halves and a split layer's two layers both inherit the
    // variations. Merging: the host layer keeps its own, the merged-in layer's are dropped
    void SplitInheritsAndMergeKeepsHostVariations()
    {
        AddFrame();
        DrawStick(QPointF(400, 100), QPointF(400, 200));
        DrawStick(QPointF(400, 200), QPointF(450, 250));
        QVERIFY(view->EditStickVariations([](StickData &data){ AddVariation(data, "stick b"); }));
        QVERIFY(view->EditVariations(CurrentStickFigure(), [](StickFigureData &data){ AddVariation(data, "layer b"); }));
        StickFigure *figure = CurrentStickFigure();
        StickData *child = figure->current_stick;
        QCOMPARE(child->variations.Count(), 2);

        StickData *half = figure->Chop(child);
        QCOMPARE(half->variations.names, child->variations.names);
        QVERIFY(half->variations.snapshots[0] != child->variations.snapshots[0]); // copies, not shared
        CurrentFrame()->total_sticks.append(half);

        figure->current_stick = child;
        view->SplitStickFigure();
        StickFigure *branch = CurrentStickFigure();
        QVERIFY(branch != figure);
        QCOMPARE(branch->variations.names, QStringList({"Variation 1", "layer b"}));
        QCOMPARE(figure->variations.names, QStringList({"Variation 1", "layer b"}));
        QVERIFY(branch->variations.snapshots[0] != figure->variations.snapshots[0]);
        QCOMPARE(branch->master_stick->variations.Count(), 2); // the stick's own come along

        view->RemoveHandles(figure);
        MergeStickFigures(figure, figure->master_stick, branch);
        view->AddHandles(figure);
        QCOMPARE(figure->variations.names, QStringList({"Variation 1", "layer b"}));
    }

    // ---- Morph rig (morphrig.h, FREEHAND sticks): chain rules, skin, stream, tools, memory, bench ----
private:
    static bool Near(const QPointF &a, const QPointF &b, double tolerance = 1.5)
    {
        return QLineF(a, b).length() <= tolerance;
    }

    // A FREEHAND made from a drawn stick, outside draw mode: one layer on a 100x100 grid holding a
    // horizontal red bar (grid x 5..95, y 45..55), painted 1 scene unit per grid pixel; no rig yet
    StickData *BarFreehand(QPointF origin)
    {
        StickData *stick = DrawStick(origin, origin + QPointF(0, 100));
        stick->stick_type = StickData::FREEHAND;
        QImage image(100, 100, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        QPainter(&image).fillRect(QRect(5, 45, 90, 10), Qt::red);
        FreehandLayer layer;
        layer.name = "Layer 1";
        layer.image = image;
        stick->freehand_layers = { layer };
        stick->freehand_grid = QSize(100, 100);
        stick->img_w_scale = stick->img_h_scale = 1;
        stick->img_offset = QPointF();
        stick->img_angle_offset = 0;
        stick->RebuildFreehandComposite();
        stick->view->Refresh(0);
        return stick;
    }

    // paints the whole scene once, as the canvas would (paint() of every item on the GUI thread)
    void RenderScene()
    {
        QImage target(400, 300, QImage::Format_ARGB32_Premultiplied);
        target.fill(Qt::transparent);
        QPainter p(&target);
        scene->render(&p);
    }

    // the vertex rig used by several slots: root -> a -> b, a -> c, and a second root
    static QList<MorphVertex> TwoRigs()
    {
        auto vertex = [](QPointF at, int parent){
            MorphVertex v;
            v.rest = v.pos = at;
            v.parent = parent;
            return v;
        };
        return { vertex(QPointF(0, 0), -1), vertex(QPointF(10, 0), 0), vertex(QPointF(20, 0), 1),
                 vertex(QPointF(50, 50), -1), vertex(QPointF(10, 10), 1) };
    }

private slots:
    // The stick chain rule on vertices (StickGraphicsItem::Rotate()/Manipulate()): a dragged vertex
    // turns about its parent at fixed length and its subtree translates (children keep their angle),
    // Ctrl moves it alone, a root translates its whole tree and never the other rig; the rest edit
    // moves rest and pose together; subtree removal renumbers the parents; repair and compatibility.
    void MorphRigChainRules()
    {
        QList<MorphVertex> rig = TwoRigs();
        QCOMPARE(MorphSubtree(rig, 1), QList<int>({ 1, 2, 4 }));
        QCOMPARE(MorphSubtree(rig, 3), QList<int>({ 3 }));
        QVERIFY(MorphSubtree(rig, 9).isEmpty());
        QVERIFY(!MorphPosed(rig));

        MoveMorphVertex(rig, 1, QPointF(0, 30), false, false); // a points down, length 10 kept
        QVERIFY(Near(rig[1].pos, QPointF(0, 10), 1e-9));
        QVERIFY(Near(rig[2].pos, QPointF(10, 10), 1e-9));     // translated by (-10, 10)
        QVERIFY(Near(rig[4].pos, QPointF(0, 20), 1e-9));
        QCOMPARE(rig[0].pos, QPointF(0, 0));
        QCOMPARE(rig[3].pos, QPointF(50, 50));
        QCOMPARE(rig[1].rest, QPointF(10, 0));                 // the pose leaves the rest alone
        QVERIFY(MorphPosed(rig));
        // a's bone turned +90 degrees about the root: T_a takes the rest point (20, 0) to (0, 20)
        QVERIFY(Near(MorphBoneTransform(rig, 1).map(QPointF(20, 0)), QPointF(0, 20), 1e-9));
        // b kept its direction from a: no turn, a translation
        QVERIFY(Near(MorphBoneTransform(rig, 2).map(QPointF(20, 0)), QPointF(10, 10), 1e-9));

        MoveMorphVertex(rig, 2, QPointF(30, 30), true, false); // Ctrl: b alone
        QCOMPARE(rig[2].pos, QPointF(30, 30));
        QVERIFY(Near(rig[1].pos, QPointF(0, 10), 1e-9));
        MoveMorphVertex(rig, 0, QPointF(5, 5), false, false);  // the root drags its tree only
        QVERIFY(Near(rig[1].pos, QPointF(5, 15), 1e-9));
        QVERIFY(Near(rig[2].pos, QPointF(35, 35), 1e-9));
        QCOMPARE(rig[3].pos, QPointF(50, 50));

        QList<MorphVertex> setup = TwoRigs();
        MoveMorphVertex(setup, 3, QPointF(60, 50), false, true); // rest edit of the second root
        QCOMPARE(setup[3].rest, QPointF(60, 50));
        QCOMPARE(setup[3].pos, QPointF(60, 50));
        QVERIFY(!MorphPosed(setup));                            // an unposed rig stays unposed

        RemoveMorphSubtree(rig, 1); // a, b and c go
        QCOMPARE(rig.size(), 2);
        QCOMPARE(rig[0].parent, -1);
        QCOMPARE(rig[1].parent, -1);
        QCOMPARE(rig[1].pos, QPointF(50, 50));
        QList<MorphVertex> branches = TwoRigs();
        RemoveMorphSubtree(branches, 3); // c (index 4, parent a = 1) keeps its parent, now at index 3
        QCOMPARE(branches.size(), 4);
        QCOMPARE(branches[3].parent, 1);
        RemoveMorphSubtree(branches, 7); // out of range: nothing
        QCOMPARE(branches.size(), 4);

        QVERIFY(MorphRigsCompatible(TwoRigs(), setup));
        QVERIFY(!MorphRigsCompatible(TwoRigs(), branches));
        QList<MorphVertex> bad = TwoRigs();
        bad[1].parent = 3;  // a parent after its child
        bad[2].parent = -7;
        bad[3].weight = 4;
        bad[4].size = -2;
        RepairMorphRig(bad);
        QCOMPARE(bad[1].parent, -1);
        QCOMPARE(bad[2].parent, -1);
        QCOMPARE(bad[3].weight, 1.0);
        QCOMPARE(bad[4].size, 0.0);
    }

    // The skin: an unposed rig returns the very image; a bone turned 90 degrees carries the pixels
    // near its tip and leaves a hole where they were; zero weights move nothing even when posed; a
    // fold keeps the most moved part on top; a squeezed band averages what it covers.
    void MorphDeformMovesPixels()
    {
        QImage image(64, 64, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        QPainter(&image).fillRect(QRect(38, 28, 8, 8), Qt::red); // around the tip (42, 32)
        MorphVertex root, tip;
        root.rest = root.pos = QPointF(10, 32);
        root.size = 12;
        tip.rest = tip.pos = QPointF(42, 32);
        tip.parent = 0;
        tip.size = 40; // the block sits in the near-full part of the falloff (weight > 0.95)
        QList<MorphVertex> rig = { root, tip };
        QPoint at;
        const QImage same = DeformImage(image, QPoint(3, 4), rig, &at);
        QCOMPARE(same.cacheKey(), image.cacheKey());
        QCOMPARE(at, QPoint(3, 4));

        MoveMorphVertex(rig, 1, QPointF(10, 80), false, false); // the tip swings down to (10, 64)
        QVERIFY(Near(rig[1].pos, QPointF(10, 64), 1e-9));
        const QImage moved = DeformImage(image, QPoint(), rig, &at);
        auto alpha = [&](const QImage &img, const QPoint &origin, QPoint grid){
            const QPoint px = grid - origin;
            return img.valid(px) ? qAlpha(img.pixel(px)) : 0;
        };
        QVERIFY(alpha(moved, at, QPoint(10, 64)) > 200); // the block landed with the tip
        QCOMPARE(alpha(moved, at, QPoint(42, 32)), 0);   // and left its place
        QVERIFY(moved.height() + at.y() > 64);           // the result grew past the source

        rig[0].weight = rig[1].weight = 0;
        const QImage still = DeformImage(image, QPoint(), rig, &at);
        QCOMPARE(at, QPoint(0, 0));
        QCOMPARE(still, image);                          // pixel for pixel

        // A fold: a vertex moved 1.2 and 1.75 x its size turns the cells ahead of it over. The vertex's
        // own pixels must stay on top in every direction (mesh order hid them moving right or down).
        QImage ramp(256, 256, QImage::Format_ARGB32_Premultiplied);
        for (int y = 0; y < 256; y++)
            for (int x = 0; x < 256; x++)
                ramp.setPixel(x, y, qRgba(x, y, 0, 255));
        for (double travel : {48.0, 70.0}) {
            for (const QPointF &dir : {QPointF(1, 0), QPointF(-1, 0), QPointF(0, 1), QPointF(0, -1)}) {
                MorphVertex v;
                v.rest = v.pos = QPointF(128, 128);
                v.size = 40;
                QList<MorphVertex> fold = { v };
                MoveMorphVertex(fold, 0, v.rest + dir * travel, true, false);
                const QImage folded = DeformImage(ramp, QPoint(), fold, &at);
                const QRgb landed = folded.pixel(fold[0].pos.toPoint() - at);
                QVERIFY2(qAbs(qRed(landed) - 128) <= 3 && qAbs(qGreen(landed) - 128) <= 3,
                         qPrintable(QString("travel %1 dir (%2, %3): shows (%4, %5)").arg(travel)
                                    .arg(dir.x()).arg(dir.y()).arg(qRed(landed)).arg(qGreen(landed))));
            }
        }

        // A squeeze: 4 px black and white columns, a vertex moved 0.6 x its size to the right. Output
        // pixels 95-97 of its row each cover 3-9 source pixels, so they must average both colours; one
        // bilinear sample per pixel drew them pure white (255, 255, 240): the jagged band.
        QImage stripes(128, 64, QImage::Format_ARGB32_Premultiplied);
        for (int y = 0; y < 64; y++)
            for (int x = 0; x < 128; x++)
                stripes.setPixel(x, y, (x / 4) % 2 ? qRgba(255, 255, 255, 255) : qRgba(0, 0, 0, 255));
        MorphVertex squeezer;
        squeezer.rest = squeezer.pos = QPointF(64, 32);
        squeezer.size = 40;
        QList<MorphVertex> squeeze = { squeezer };
        MoveMorphVertex(squeeze, 0, QPointF(88, 32), true, false);
        const QImage squeezed = DeformImage(stripes, QPoint(), squeeze, &at);
        for (int x = 95; x <= 97; x++) {
            const int red = qRed(squeezed.pixel(QPoint(x, 32) - at));
            QVERIFY2(red >= 30 && red <= 235, qPrintable(QString("x %1: %2").arg(x).arg(red)));
        }
    }

    // The rig is a property of the stick: the FREEHAND trailer (FREEHAND_LAYERS_MORPH) streams it,
    // cropped with the layers; Clone()/CopyFrom() copy it; a format-2 trailer loads with no rig; a
    // bad parent from a file becomes a root; inbetweens blend identical rigs.
    void MorphRigRoundTrip()
    {
        StickData source;
        source.stick_type = StickData::FREEHAND;
        source.my_line = QLineF(20, 20, 20, 60);
        QImage image(10, 10, QImage::Format_ARGB32);
        image.fill(Qt::transparent);
        QPainter(&image).fillRect(QRect(2, 3, 4, 5), Qt::blue); // the crop moves the grid by (2, 3)
        FreehandLayer layer;
        layer.image = image;
        source.freehand_layers = { layer };
        source.RebuildFreehandComposite();
        source.morph_vertices = TwoRigs();
        source.morph_vertices[2].pos = QPointF(25, 5);
        source.morph_vertices[4].weight = 0.25;
        source.morph_vertices[4].size = 7;
        source.morph_binding = MorphBinding::Bones; // per stick, after the rig (FREEHAND_LAYERS_MORPH_BINDING)

        QByteArray bytes;
        {
            QDataStream out(&bytes, QIODevice::WriteOnly);
            out << source;
        }
        StickData loaded;
        {
            QDataStream in(&bytes, QIODevice::ReadOnly);
            in >> loaded;
            QCOMPARE(in.status(), QDataStream::Ok);
            QVERIFY(in.atEnd());
        }
        const QList<MorphVertex> cropped = source.CroppedFreehand().morph_vertices;
        QCOMPARE(loaded.morph_vertices, cropped);
        QCOMPARE(cropped[0].rest, QPointF(-2, -3)); // it rides its pixels
        QCOMPARE(loaded.morph_vertices[4].weight, 0.25);
        QVERIFY(loaded.morph_binding == MorphBinding::Bones);
        StickData *copy = source.Clone();
        QCOMPARE(copy->morph_vertices, source.morph_vertices);
        QVERIFY(copy->morph_binding == MorphBinding::Bones);
        delete copy;
        StickData copied;
        copied.CopyFrom(source);
        QCOMPARE(copied.morph_vertices, source.morph_vertices);
        QVERIFY(copied.morph_binding == MorphBinding::Bones);

        // a format-3 trailer (rig, no binding) loads its rig with the Circles binding: a v14 record
        // ends with the binding, so the format word goes back to 3 and the last 4 bytes go
        const QByteArray head_now = QByteArray::fromHex("00000000ffffffff00000004");
        StickData v3;
        v3.CopyFrom(source);
        v3.version = 14;
        QByteArray v3_bytes;
        {
            QDataStream out(&v3_bytes, QIODevice::WriteOnly);
            out << v3;
        }
        const int v3_at = v3_bytes.indexOf(head_now);
        QVERIFY(v3_at >= 0);
        QCOMPARE(v3_bytes.lastIndexOf(head_now), v3_at);
        v3_bytes[v3_at + head_now.size() - 1] = char(StickData::FREEHAND_LAYERS_MORPH);
        v3_bytes.chop(4);
        StickData v3_loaded;
        {
            QDataStream in(&v3_bytes, QIODevice::ReadOnly);
            in >> v3_loaded;
            QCOMPARE(in.status(), QDataStream::Ok);
            QVERIFY(in.atEnd());
        }
        QCOMPARE(v3_loaded.morph_vertices, cropped);
        QVERIFY(v3_loaded.morph_binding == MorphBinding::Circles);
        StickData applied;
        applied.CopyFrom(source);
        applied.CropFreehandLayers();
        QCOMPARE(applied.morph_vertices, cropped);

        // a format-2 trailer (no rig): a v14 record with an empty rig ends with the rig count and the
        // binding, and its trailer starts after the "no composite" pair (0, -1)
        StickData old;
        old.CopyFrom(source);
        old.morph_vertices.clear();
        old.version = 14;
        QByteArray old_bytes;
        {
            QDataStream out(&old_bytes, QIODevice::WriteOnly);
            out << old;
        }
        const QByteArray head = head_now;
        const int at = old_bytes.indexOf(head);
        QVERIFY(at >= 0);
        QCOMPARE(old_bytes.lastIndexOf(head), at);
        old_bytes[at + head.size() - 1] = char(StickData::FREEHAND_LAYERS_ORIGIN);
        old_bytes.chop(8);
        StickData old_loaded;
        {
            QDataStream in(&old_bytes, QIODevice::ReadOnly);
            in >> old_loaded;
            QCOMPARE(in.status(), QDataStream::Ok);
            QVERIFY(in.atEnd());
        }
        QVERIFY(old_loaded.morph_vertices.isEmpty());
        QCOMPARE(old_loaded.freehand_layers.size(), 1);

        // a corrupt parent is repaired on load
        StickData corrupt;
        corrupt.CopyFrom(source);
        corrupt.morph_vertices[1].parent = 4;
        QByteArray corrupt_bytes;
        {
            QDataStream out(&corrupt_bytes, QIODevice::WriteOnly);
            out << corrupt;
        }
        StickData repaired;
        {
            QDataStream in(&corrupt_bytes, QIODevice::ReadOnly);
            in >> repaired;
        }
        QCOMPARE(repaired.morph_vertices[1].parent, -1);

        // inbetweens: identical trees blend linearly, others keep the base frame's rig
        StickData end;
        end.CopyFrom(source);
        end.morph_vertices[2].pos = QPointF(45, 5);
        StickData mid;
        mid.CopyFrom(source);
        InterpolateStickData(mid, source, end, 0.5f);
        QCOMPARE(mid.morph_vertices[2].pos, QPointF(35, 5));
        end.morph_vertices.removeLast();
        StickData kept;
        kept.CopyFrom(source);
        InterpolateStickData(kept, source, end, 0.5f);
        QCOMPARE(kept.morph_vertices, source.morph_vertices);
    }

    // The three tools through real mouse events on the canvas: Add starts a new rig and Ctrl builds
    // a chain from the selected vertex (rest view, one undo step per vertex); Edit moves the rest setup without posing; Move
    // turns a vertex about its parent (chain follows, pixels deform), Ctrl moves it alone; the
    // weight/size edit is one step; Delete takes the subtree; undo brings it back; Esc leaves.
    void MorphToolsViaRealMouseEvents()
    {
        AddFrame();
        view->resize(800, 600);
        StickData *stick = BarFreehand(QPointF(300, 150));
        view->ClearUndo();
        const QTransform to_scene = stick->view->FreehandGridToScene();
        auto at = [&](const QPointF &grid){ return view->mapFromScene(to_scene.map(grid)); };
        auto click = [&](const QPointF &grid, Qt::KeyboardModifiers mods = Qt::NoModifier){
            QTest::mousePress(view->viewport(), Qt::LeftButton, mods, at(grid));
            QTest::mouseRelease(view->viewport(), Qt::LeftButton, mods, at(grid));
        };
        auto drag = [&](const QPointF &from, const QPointF &to, Qt::KeyboardModifiers mods = Qt::NoModifier){
            QTest::mousePress(view->viewport(), Qt::LeftButton, mods, at(from));
            for (int k = 1; k <= 4; k++) {
                const QPoint p = at(from + (to - from) * k / 4.0);
                QMouseEvent move(QEvent::MouseMove, QPointF(p), QPointF(view->viewport()->mapToGlobal(p)),
                                 Qt::NoButton, Qt::LeftButton, mods);
                QApplication::sendEvent(view->viewport(), &move);
            }
            QTest::mouseRelease(view->viewport(), Qt::LeftButton, mods, at(to));
        };
        auto rig = [this]() -> const QList<MorphVertex> & { return view->MorphStick()->morph_vertices; };

        view->SetVectorTool(MyView::VT_MORPH_ADD);
        QCOMPARE(view->vector_tool, int(MyView::VT_MORPH_ADD));
        QVERIFY(stick->view->MorphRestView());
        click(QPointF(10, 50));
        click(QPointF(50, 50), Qt::ControlModifier); // Ctrl: continues the chain from the selected one
        click(QPointF(90, 50), Qt::ControlModifier);
        click(QPointF(50, 90)); // a plain click: a second rig
        QCOMPARE(rig().size(), 4);
        QCOMPARE(rig()[0].parent, -1);
        QCOMPARE(rig()[1].parent, 0);
        QCOMPARE(rig()[2].parent, 1);
        QCOMPARE(rig()[3].parent, -1);
        QVERIFY(Near(rig()[2].rest, QPointF(90, 50)));
        QCOMPARE(view->undo_stack->count(), 4);
        click(QPointF(50, 50)); // on a vertex: picks it, adds nothing
        QCOMPARE(rig().size(), 4);
        QCOMPARE(stick->view->morph_selected, 1);
        QCOMPARE(view->undo_stack->count(), 4);
        RenderScene();

        view->SetVectorTool(MyView::VT_MORPH_EDIT);
        drag(QPointF(90, 50), QPointF(50, 0)); // the chain rule on the rest setup: b turns about a, length 40
        QVERIFY(Near(rig()[2].rest, QPointF(50, 10)));
        QVERIFY(!MorphPosed(rig()));            // no pose appears
        QCOMPARE(view->undo_stack->count(), 5);
        drag(QPointF(50, 10), QPointF(80, 50), Qt::ControlModifier); // Ctrl: b alone, anywhere
        QVERIFY(Near(rig()[2].rest, QPointF(80, 50)));
        QVERIFY(Near(rig()[1].rest, QPointF(50, 50)));
        QVERIFY(!MorphPosed(rig()));
        QCOMPARE(view->undo_stack->count(), 6);

        view->SetVectorTool(MyView::VT_MORPH_MOVE);
        QVERIFY(!view->MorphStick()->view->MorphRestView());
        drag(QPointF(80, 50), QPointF(50, 95)); // turns about (50, 50): length 30 kept
        QVERIFY(Near(rig()[2].pos, QPointF(50, 80)));
        QVERIFY(Near(rig()[2].rest, QPointF(80, 50)));
        QCOMPARE(view->undo_stack->count(), 7);
        // the pixels near the turned tip follow it (straight from the view's skin cache)
        RenderScene();
        StickGraphicsItem *item = view->MorphStick()->view;
        QCOMPARE(item->morph_cache.size(), 1);
        const auto &skin = item->morph_cache[0];
        const QPoint below = QPoint(50, 77) - skin.origin;
        QVERIFY(skin.image.valid(below) && qAlpha(skin.image.pixel(below)) > 0);
        drag(QPointF(50, 50), QPointF(45, 45), Qt::ControlModifier); // a alone
        QVERIFY(Near(rig()[1].pos, QPointF(45, 45)));
        QVERIFY(Near(rig()[2].pos, QPointF(50, 80)));
        QCOMPARE(view->undo_stack->count(), 8);

        view->SelectMorphVertex(2);
        QVERIFY(view->SetMorphVertexParams(50, 30));
        QVERIFY(view->SetMorphVertexParams(60, 30)); // joins the same step
        QVERIFY(!view->SetMorphVertexParams(60, 30)); // nothing changed
        QCOMPARE(view->undo_stack->count(), 9);
        QCOMPARE(rig()[2].weight, 0.6);
        QCOMPARE(rig()[2].size, 30.0);

        click(QPointF(45, 45)); // pick a (posed position)
        QCOMPARE(view->MorphStick()->view->morph_selected, 1);
        QTest::keyClick(view, Qt::Key_Delete);
        QCOMPARE(rig().size(), 2); // a and b went; the second rig is now index 1
        QCOMPARE(rig()[1].parent, -1);
        QCOMPARE(view->undo_stack->count(), 10);
        view->Undo(); // the frame is rebuilt: everything is read afresh through MorphStick()
        QCOMPARE(view->vector_tool, int(MyView::VT_MORPH_MOVE));
        QCOMPARE(rig().size(), 4);
        RenderScene();

        QTest::keyClick(view, Qt::Key_Escape);
        QCOMPARE(view->vector_tool, int(MyView::VT_NONE));
        QVERIFY(!view->MorphStick()->view->MorphOverlayShown());
    }

    // No loose ends, no dangling references: rigs copied through every copy path are equal and
    // independent; deleting the vertex, the figure or the frame, or undoing under a gesture with a
    // morph tool active, leaves the next events, keys and paints safe; the scene item count and the
    // skin cache come back to where they were.
    void MorphRigMemorySafety()
    {
        // a canvas tool armed by an earlier slot would take the clicks that find no morph stick
        view->SetTool(NOTOOL);
        AddFrame();
        view->resize(800, 600);
        StickData *stick = BarFreehand(QPointF(300, 150));
        stick->morph_vertices = TwoRigs();
        for (MorphVertex &v : stick->morph_vertices) {
            v.rest += QPointF(30, 40);
            v.pos = v.rest;
        }
        stick->morph_vertices[2].pos += QPointF(0, 15); // posed
        const QList<MorphVertex> original = stick->morph_vertices;

        // stick branch copy/paste
        view->my_animation->UpdateSelection(stick);
        QVERIFY(view->CopyStickBranch().isEmpty());
        QVERIFY(view->PasteStickBranch().isEmpty());
        StickData *pasted = CurrentStickFigure()->current_stick;
        QVERIFY(pasted != nullptr);
        QCOMPARE(pasted->morph_vertices, original);
        pasted->morph_vertices[0].pos = QPointF(-99, -99);
        StickData *live = nullptr;
        for (StickData *s : CurrentFrame()->total_sticks)
            if (s->stick_type == StickData::FREEHAND && s != pasted)
                live = s;
        QVERIFY(live != nullptr);
        QCOMPARE(live->morph_vertices, original); // the paste does not share storage that writes back

        // frame copy/paste, then delete the pasted frame
        const int index = CurrentFrame()->frame_number;
        FrameData *buffer = ExtractFrameData(*CurrentFrame());
        view->InsertFrames(index + 1, { buffer->Clone() });
        Frame *copy_frame = view->my_animation->frame_list[index + 1];
        int rigs = 0;
        StickData cropped_source;
        cropped_source.CopyFrom(*stick);
        const QList<MorphVertex> cropped = cropped_source.CroppedFreehand().morph_vertices; // written cropped
        // stick_list, not total_sticks: "Paste sticks" leaves the pasted clones' order equal to the
        // originals' (no UpdateFrameOrder()), so a rebuilt total_sticks can miss one of them
        for (StickFigure *figure : copy_frame->stick_figures)
            for (StickData *s : figure->stick_list)
                if (s->stick_type == StickData::FREEHAND && (s->morph_vertices == original || s->morph_vertices == cropped)) {
                    s->morph_vertices.clear(); // editing the copy...
                    rigs++;
                }
        QVERIFY(rigs >= 1);
        QVERIFY(view->DeleteFrames(index + 1, 1));
        view->MoveToFrame(view->my_animation->frame_list[index]);
        bool found = false;
        for (StickFigure *figure : CurrentFrame()->stick_figures)
            for (StickData *s : figure->stick_list)
                found = found || s->morph_vertices == original; // ...left the source frame's alone
        QVERIFY(found);
        delete buffer;

        // the library copy is cropped, its rig with it
        live = view->MorphStick() ? view->MorphStick() : live;
        view->my_animation->UpdateSelection(live);
        StickFigure *library = view->AddStickFigureToLibrary("morph rig");
        QVERIFY(library != nullptr);
        bool library_rig = false;
        for (StickData *s : library->stick_list)
            library_rig = library_rig || (s->stick_type == StickData::FREEHAND && s->morph_vertices.size() == original.size());
        QVERIFY(library_rig);

        // loose ends, on a fresh frame (no pasted clones): create -> pose -> delete -> undo leaves the
        // scene as it was
        AddFrame();
        StickData *rigged = BarFreehand(QPointF(300, 150));
        rigged->morph_vertices = original;
        view->my_animation->UpdateSelection(rigged);
        view->SetVectorTool(MyView::VT_MORPH_MOVE);
        QCOMPARE(view->vector_tool, int(MyView::VT_MORPH_MOVE));
        // the baseline after one neutral restore: the DrawStick() fixture adds handles the app's own
        // AddHandles() (run by every restore) does not, so only restored scenes compare
        view->StoreUndo();
        view->Undo();
        RenderScene();
        const int items = scene->items().size();
        view->MorphStick()->view->morph_selected = 1;
        QVERIFY(view->DeleteSelectedMorphVertex());
        RenderScene();
        view->Undo();
        RenderScene();
        QCOMPARE(scene->items().size(), items);
        QCOMPARE(view->MorphStick()->morph_vertices, original);
        QVERIFY(view->MorphStick()->view->morph_cache.size() <= 1);
        view->MorphStick()->morph_vertices.clear(); // no rig: the skin cache empties at the next paint
        view->MorphStick()->view->Refresh(0);
        RenderScene();
        QVERIFY(view->MorphStick()->view->morph_cache.isEmpty());
        view->Undo();
        view->Redo();

        // a gesture whose vertex is undone away under it: the next events and paint stay safe
        StickData *s = view->MorphStick();
        QVERIFY(s != nullptr);
        s->morph_vertices = original;
        const QTransform to_scene = s->view->FreehandGridToScene();
        const QPoint on_b = view->mapFromScene(to_scene.map(original[2].pos));
        QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, on_b); // picks b: a gesture is on
        view->Undo(); // the frame is rebuilt mid-gesture, back to before the freehand was drawn
        QTest::mouseMove(view->viewport(), on_b + QPoint(20, 20));
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, on_b + QPoint(20, 20));
        RenderScene();
        view->Redo(); // back to the freehand (the move found no vertex to drag, or its own step was undone)
        RenderScene();
        StickData *now = view->MorphStick();
        QVERIFY(now != nullptr);
        QVERIFY(now->view->morph_selected >= -1 && now->view->morph_selected < now->morph_vertices.size());
        // Delete with a vertex selected: the morph tool takes the key (b has no children)
        now->morph_vertices = original;
        view->SelectMorphVertex(2);
        QTest::keyClick(view, Qt::Key_Delete);
        QCOMPARE(view->MorphStick()->morph_vertices.size(), original.size() - 1);
        RenderScene();

        // the layer goes (the layer delete as the app runs it: its row selected, another layer kept)
        // with the tool on and a vertex selected: the next press finds no morph stick and leaves
        StickFigure *doomed = CurrentStickFigure();
        view->SelectMorphVertex(1);
        AddStick();
        view->my_animation->UpdateSelection(doomed);
        QCOMPARE(view->vector_tool, int(MyView::VT_MORPH_MOVE));
        my_stick_figure_widget_list->clearSelection();
        doomed->linked_item->setSelected(true);
        view->DeleteStickFigure();
        QCOMPARE(CurrentFrame()->stick_figures.count(), 1);
        QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, on_b);
        QTest::mouseMove(view->viewport(), on_b + QPoint(5, 5));
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, on_b + QPoint(5, 5));
        QCOMPARE(view->vector_tool, int(MyView::VT_NONE));
        RenderScene();

        // a frame with a rig, the tool on and a vertex selected is deleted: the next press and paint are safe
        AddFrame();
        StickData *other = BarFreehand(QPointF(300, 150));
        other->morph_vertices = original;
        view->SetVectorTool(MyView::VT_MORPH_MOVE);
        QCOMPARE(view->vector_tool, int(MyView::VT_MORPH_MOVE));
        view->SelectMorphVertex(2);
        QVERIFY(view->DeleteFrames(CurrentFrame()->frame_number, 1));
        QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, on_b);
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, on_b);
        RenderScene();
        if (StickData *left = view->MorphStick())
            QVERIFY(left->view->morph_selected < left->morph_vertices.size());
        view->ExitVectorMode();
        view->MoveToFrame(view->my_animation->frame_list.last());
        view->SetTool(NOTOOL);
    }

    // The Bones binding (per FREEHAND stick, the morph tools' Weights row): the segment transform lands both ends of a
    // stretched bone and equals the stick-rule one on a chain pose; a lone vertex moved past its circle
    // carries the whole drawing, pixel for pixel, through the threaded bands (Circles folds there); pixels past a turned bone's
    // circle turn with it (Circles leaves them); two sticks skin by their own binding, and switching
    // one is one undo step that re-skins it.
    void MorphBonesBinding()
    {
        MorphVertex root, tip;
        root.rest = root.pos = QPointF(10, 32);
        root.size = 12;
        tip.rest = tip.pos = QPointF(42, 32);
        tip.parent = 0;
        tip.size = 12;
        QList<MorphVertex> rig = { root, tip };
        MoveMorphVertex(rig, 1, QPointF(10, 80), false, false); // chain rule: the tip swings to (10, 64)
        for (const QPointF &x : {QPointF(10, 32), QPointF(42, 32), QPointF(60, 20)})
            QVERIFY(Near(MorphSegmentTransform(rig, 1).map(x), MorphBoneTransform(rig, 1).map(x), 1e-6));
        QList<MorphVertex> stretched = { root, tip };
        MoveMorphVertex(stretched, 1, QPointF(70, 50), true, false); // Ctrl: the bone stretches
        QVERIFY(Near(MorphSegmentTransform(stretched, 1).map(QPointF(10, 32)), QPointF(10, 32), 1e-6));
        QVERIFY(Near(MorphSegmentTransform(stretched, 1).map(QPointF(42, 32)), QPointF(70, 50), 1e-6));

        // 512 x 512: about 8000 moved triangles, so the threaded bands draw it (a gap between two
        // bands, or a row drawn twice from another band, would break the pixel-for-pixel copy)
        QImage image(512, 512, QImage::Format_ARGB32_Premultiplied);
        for (int y = 0; y < 512; y++)
            for (int x = 0; x < 512; x++)
                image.setPixel(x, y, qRgba(x / 2, y / 2, 128, 255));
        MorphVertex lone;
        lone.rest = lone.pos = QPointF(35, 36);
        lone.size = 40;
        QList<MorphVertex> one = { lone };
        MoveMorphVertex(one, 0, QPointF(95, 36), true, false); // 1.5 x its size
        QPoint at;
        const QImage carried = DeformImage(image, QPoint(3, 4), one, &at, nullptr, MorphBinding::Bones);
        QCOMPARE(at, QPoint(63, 4));
        QCOMPARE(carried, image);

        QImage block(80, 64, QImage::Format_ARGB32_Premultiplied);
        block.fill(Qt::transparent);
        QPainter(&block).fillRect(QRect(58, 30, 4, 4), Qt::red); // 18 px past the tip, outside its circle
        auto alpha = [&](const QImage &img, const QPoint &origin, QPoint grid){
            const QPoint px = grid - origin;
            return img.valid(px) ? qAlpha(img.pixel(px)) : 0;
        };
        const QImage bent = DeformImage(block, QPoint(), rig, &at, nullptr, MorphBinding::Bones);
        QVERIFY(alpha(bent, at, QPoint(10, 81)) > 200); // (60, 32) turned 90 degrees about the root: (10, 82)
        QCOMPARE(alpha(bent, at, QPoint(60, 32)), 0);
        const QImage left = DeformImage(block, QPoint(), rig, &at, nullptr, MorphBinding::Circles);
        QVERIFY(alpha(left, at, QPoint(60, 32)) > 200);

        // per stick: two bars in one frame with the same pose, one per binding, skin differently; the
        // morph tools' SetMorphBinding() switches one as one undo step, and undo puts it back
        AddFrame();
        view->resize(800, 600);
        auto posed_bar = [this](QPointF origin){
            StickData *bar = BarFreehand(origin);
            MorphVertex shoulder, hand;
            shoulder.rest = shoulder.pos = QPointF(20, 50);
            shoulder.size = 20;
            hand.rest = hand.pos = QPointF(60, 50);
            hand.parent = 0;
            hand.size = 20;
            bar->morph_vertices = { shoulder, hand };
            MoveMorphVertex(bar->morph_vertices, 1, QPointF(20, 90), false, false);
            bar->view->Refresh(0);
            return bar;
        };
        StickData *circles_bar = posed_bar(QPointF(100, 150));
        StickData *bones_bar = posed_bar(QPointF(300, 150));
        bones_bar->morph_binding = MorphBinding::Bones;
        bones_bar->view->Refresh(0);
        RenderScene();
        QVERIFY(circles_bar->view->morph_cache.value(0).binding == MorphBinding::Circles);
        QVERIFY(bones_bar->view->morph_cache.value(0).binding == MorphBinding::Bones);
        const QImage circles_skin = circles_bar->view->morph_cache.value(0).image;
        QVERIFY(bones_bar->view->morph_cache.value(0).image != circles_skin);

        auto bones_sticks = [this]{
            int count = 0;
            for (StickData *s : view->my_animation->CurrentFrame()->total_sticks)
                count += s->stick_type == StickData::FREEHAND && s->morph_binding == MorphBinding::Bones;
            return count;
        };
        view->my_animation->UpdateSelection(circles_bar);
        view->SetVectorTool(MyView::VT_MORPH_MOVE);
        QCOMPARE(view->MorphStick(), circles_bar);
        const int steps = view->undo_stack->count();
        QVERIFY(view->SetMorphBinding(MorphBinding::Bones));
        QVERIFY(!view->SetMorphBinding(MorphBinding::Bones)); // already Bones: no second step
        QCOMPARE(view->undo_stack->count(), steps + 1);
        QCOMPARE(bones_sticks(), 2);
        RenderScene();
        QVERIFY(circles_bar->view->morph_cache.value(0).image != circles_skin); // re-skinned
        view->Undo();
        QCOMPARE(bones_sticks(), 1);
        view->ExitVectorMode();
        view->SetTool(NOTOOL);
    }

    // MyView::ApplyMorphPose(): the posed drawing becomes the layers and pos the rest, as one undo
    // step; the canvas looks the same before and after (the bend swings the bar's end out of the
    // old grid, so the re-fitted grid must keep every pixel in place); undo restores the pose
    void MorphApplyPose()
    {
        AddFrame();
        view->resize(800, 600);
        StickData *bar = BarFreehand(QPointF(100, 150));
        MorphVertex shoulder, hand;
        shoulder.rest = shoulder.pos = QPointF(20, 50);
        shoulder.size = 20;
        hand.rest = hand.pos = QPointF(60, 50);
        hand.parent = 0;
        hand.size = 30;
        bar->morph_vertices = { shoulder, hand };
        MoveMorphVertex(bar->morph_vertices, 1, QPointF(20, 90), false, false);
        bar->view->Refresh(0);
        const QList<MorphVertex> posed = bar->morph_vertices;
        const QImage layer_before = bar->freehand_layers[0].image;
        const QRectF area(QPointF(0, 0), QSizeF(400, 400));
        auto render = [this, &area]{
            QImage target(area.size().toSize(), QImage::Format_ARGB32_Premultiplied);
            target.fill(Qt::transparent);
            QPainter p(&target);
            scene->render(&p, QRectF(QPointF(0, 0), area.size()), area);
            return target;
        };
        view->my_animation->UpdateSelection(bar);
        const QImage before = render(); // no morph tool yet: no overlay in the picture

        view->SetVectorTool(MyView::VT_MORPH_MOVE);
        QCOMPARE(view->MorphStick(), bar);
        const int steps = view->undo_stack->count();
        // a pose whose warp would pass MORPH_MAX_SIDE is refused: no undo step, nothing changed
        bar->morph_vertices[1].pos = QPointF(60, 9000);
        QVERIFY(!view->ApplyMorphPose());
        QCOMPARE(view->undo_stack->count(), steps);
        QVERIFY(bar->freehand_layers[0].image == layer_before);
        QCOMPARE(bar->morph_vertices[1].rest, QPointF(60, 50));
        bar->morph_vertices = posed;
        QVERIFY(view->ApplyMorphPose());
        QVERIFY(!view->ApplyMorphPose()); // unposed now: nothing to apply, no step
        QCOMPARE(view->undo_stack->count(), steps + 1);
        QVERIFY(!MorphPosed(bar->morph_vertices));
        QVERIFY(bar->freehand_layers[0].image != layer_before);
        view->ExitVectorMode();
        view->SetTool(NOTOOL);
        const QImage after = render();
        int differ = 0, painted = 0;
        for (int y = 0; y < before.height(); y++)
            for (int x = 0; x < before.width(); x++) {
                const QRgb a = before.pixel(x, y), b = after.pixel(x, y);
                painted += qAlpha(a) > 0;
                differ += qAbs(qRed(a) - qRed(b)) > 96 || qAbs(qAlpha(a) - qAlpha(b)) > 96;
            }
        QVERIFY(painted > 0);
        QVERIFY2(differ * 20 < painted, qPrintable(QString("%1 of %2 painted pixels moved").arg(differ).arg(painted)));

        view->Undo(); // rebuilds the frame: find the bar again
        StickData *restored = nullptr;
        for (StickData *s : view->my_animation->CurrentFrame()->total_sticks)
            if (s->stick_type == StickData::FREEHAND && !s->morph_vertices.isEmpty())
                restored = s;
        QVERIFY(restored != nullptr);
        QVERIFY(restored->morph_vertices == posed);
        QVERIFY(restored->freehand_layers[0].image == layer_before);
    }

    // ---- Morph benchmarks: print BENCH lines, assert nothing about absolute times ----
    void BenchMorphDrag()
    {
        AddFrame();
        view->resize(800, 600);
        StickData *stick = DrawStick(QPointF(960, 100), QPointF(960, 200));
        stick->stick_type = StickData::FREEHAND;
        const QSize grid(1920, 1080);
        QList<FreehandLayer> layers;
        for (int l = 0; l < 3; l++) {
            QImage image(grid, QImage::Format_ARGB32_Premultiplied);
            image.fill(Qt::transparent);
            QPainter p(&image);
            p.setRenderHint(QPainter::Antialiasing);
            p.setBrush(QColor(60 * l, 120, 200 - 50 * l));
            p.setPen(Qt::NoPen);
            p.drawEllipse(QRectF(200 + 300 * l, 250, 900, 500)); // about a third of the grid each
            FreehandLayer layer;
            layer.image = image;
            layers << layer;
        }
        stick->freehand_layers = layers;
        stick->freehand_grid = grid;
        stick->img_w_scale = stick->img_h_scale = 19.2f; // 1920 scene units wide, 1 per grid pixel
        stick->img_offset = QPointF();
        stick->img_angle_offset = 0;
        stick->RebuildFreehandComposite();
        for (int i = 0; i < 10; i++) { // a chain across the drawing
            MorphVertex v;
            v.rest = v.pos = QPointF(300 + 140 * i, 500);
            v.parent = i - 1;
            v.size = 120;
            stick->morph_vertices << v;
        }
        stick->view->Refresh(0);
        QImage target(1920, 1080, QImage::Format_ARGB32_Premultiplied);
        const int steps = 100;
        QElapsedTimer timer;
        qint64 skin_ns = 0, render_ns = 0, bones_ns = 0;
        QVector<MorphSkin> skins(stick->freehand_layers.size()); // kept across the drag, as the view keeps them
        QVector<MorphSkin> bone_skins(stick->freehand_layers.size());
        for (int k = 0; k < steps; k++) {
            const QPointF pivot = stick->morph_vertices[4].pos;
            const double turn = 0.4 * std::sin(k * 0.1);
            MoveMorphVertex(stick->morph_vertices, 5, pivot + QPointF(140 * std::cos(turn), 140 * std::sin(turn)), false, false);
            timer.start();
            for (int l = 0; l < stick->freehand_layers.size(); l++) {
                QPoint at;
                const FreehandLayer &layer = stick->freehand_layers[l];
                DeformImage(layer.image, layer.origin, stick->morph_vertices, &at, &skins[l]);
            }
            skin_ns += timer.nsecsElapsed();
            timer.start();
            for (int l = 0; l < stick->freehand_layers.size(); l++) {
                QPoint at;
                const FreehandLayer &layer = stick->freehand_layers[l];
                DeformImage(layer.image, layer.origin, stick->morph_vertices, &at, &bone_skins[l], MorphBinding::Bones);
            }
            bones_ns += timer.nsecsElapsed();
            stick->view->Refresh(1);
            timer.start();
            target.fill(Qt::transparent);
            QPainter p(&target);
            scene->render(&p, QRectF(target.rect()), stick->view->boundingRect());
            p.end();
            render_ns += timer.nsecsElapsed();
        }
        qint64 cache_bytes = 0;
        for (const auto &entry : stick->view->morph_cache)
            cache_bytes += entry.image.sizeInBytes();
        QWARN(qPrintable(QString("BENCH morph drag: 3 layers %1x%2, 10 vertices, %3 steps: skin %4 ms/step, render %5 ms/step, cache %6 KB in %7 entries")
                         .arg(grid.width()).arg(grid.height()).arg(steps)
                         .arg(skin_ns / 1e6 / steps, 0, 'f', 2).arg(render_ns / 1e6 / steps, 0, 'f', 2)
                         .arg(cache_bytes / 1024).arg(stick->view->morph_cache.size())));
        QWARN(qPrintable(QString("BENCH morph drag, Bones binding: skin %1 ms/step")
                         .arg(bones_ns / 1e6 / steps, 0, 'f', 2)));
        QVERIFY(stick->view->morph_cache.size() <= stick->freehand_layers.size());
        view->SetTool(NOTOOL);
    }

    void MemBenchMorph()
    {
        AddFrame();
        view->resize(800, 600);
        StickData *stick = BarFreehand(QPointF(300, 150));
        stick->morph_vertices = TwoRigs();
        for (MorphVertex &v : stick->morph_vertices) {
            v.rest = v.pos = v.rest + QPointF(30, 40);
            v.size = 30;
        }
        view->my_animation->UpdateSelection(stick);
        view->SetVectorTool(MyView::VT_MORPH_MOVE);
        const qint64 base = BenchPrivateBytes();
        for (int k = 0; k < 200; k++) {
            view->StoreUndo();
            StickData *s = view->MorphStick();
            MoveMorphVertex(s->morph_vertices, 2, s->morph_vertices[1].pos + QPointF(10 * std::cos(k * 0.05), 10 * std::sin(k * 0.05)), false, false);
            s->view->Refresh(1);
            RenderScene();
            if (k % 10 == 9)
                view->Undo();
        }
        StickData *s = view->MorphStick();
        qint64 cache_bytes = 0;
        for (const auto &entry : s->view->morph_cache)
            cache_bytes += entry.image.sizeInBytes();
        QWARN(qPrintable(QString("BENCH morph memory: 200 pose steps + 20 undos: proc=+%1 KB, cache %2 KB in %3 entries")
                         .arg((BenchPrivateBytes() - base) / 1024).arg(cache_bytes / 1024).arg(s->view->morph_cache.size())));
        QVERIFY(s->view->morph_cache.size() <= s->freehand_layers.size());
        view->ExitVectorMode();
        view->SetTool(NOTOOL);
    }

    // ---- Several animations (tabs): MyView::ActivateDocument()/DestroyDocument() ----

    // Switching animations parks one and gives the other back whole: its frames, frame rows,
    // current frame, canvas size, undo history, and ONLY its current frame's views on the canvas.
    void DocumentSwitchKeepsEachAnimation()
    {
        AnimationDocument *home = view->active_document;
        DocumentRestore restore{view, home};
        AddFrame();
        StickData *home_stick = DrawStick(QPointF(100, 100), QPointF(100, 200));
        Frame *home_frame = CurrentFrame();
        const int home_frames = view->my_animation->frame_list.count();
        const int home_undo = view->undo_stack->count();
        const qint32 home_w = W, home_h = H;
        QCOMPARE(my_frame_widget_list->count(), home_frames);

        AnimationDocument *other = OpenDocument();
        QCOMPARE(view->documents.count(), 2);
        QCOMPARE(view->active_document, other);
        QCOMPARE(view->my_animation, other->animation);
        QCOMPARE(view->undo_stack, other->undo);
        QCOMPARE(my_frame_widget_list->count(), 1);          // only the new animation's rows
        QCOMPARE(home->frame_rows.count(), home_frames);     // the others are parked, alive
        QVERIFY(home_stick->view == nullptr);                // freed with the park; the data lives on
        // this animation gets a canvas of its own size (as MyMainWindow::GetAnimationParams() does)
        W = 400; H = 300;
        my_rect->setRect(0, 0, W, H);
        StickData *other_stick = DrawStick(QPointF(50, 50), QPointF(80, 90));
        AddFrame();
        DrawStick(QPointF(60, 60), QPointF(90, 90));
        QCOMPARE(view->my_animation->frame_list.count(), 2);

        view->ActivateDocument(home);
        QCOMPARE(view->my_animation, home->animation);
        QCOMPARE(view->undo_stack, home->undo);
        QCOMPARE(view->undo_stack->count(), home_undo);
        QCOMPARE(W, home_w);
        QCOMPARE(H, home_h);
        QCOMPARE(my_rect->rect(), QRectF(0, 0, home_w, home_h));
        QCOMPARE(scene->sceneRect(), limit_rect->rect());
        QCOMPARE(CurrentFrame(), home_frame);
        QCOMPARE(view->my_animation->frame_list.count(), home_frames);
        QCOMPARE(my_frame_widget_list->count(), home_frames);
        QVERIFY(home->frame_rows.isEmpty());
        QCOMPARE(other->frame_rows.count(), 2);
        QCOMPARE(my_frame_widget_list->currentItem(), home_frame->linked_item);
        QCOMPARE(my_stick_figure_widget_list->count(), home_frame->stick_figures.count());
        QVERIFY(home_stick->view != nullptr); // rebuilt for the shown frame
        QCOMPARE(home_stick->view->scene(), scene);
        QVERIFY(other_stick->view == nullptr); // freed with the other tab's park
        // every stick view on the canvas is one of the shown frame's
        for (QGraphicsItem *item : scene->items())
            if (StickGraphicsItem *stick_view = dynamic_cast<StickGraphicsItem *>(item))
                QVERIFY(home_frame->total_sticks.contains(stick_view->data));

        view->ActivateDocument(other); // and back: the other one kept its own size and frames
        QCOMPARE(W, 400);
        QCOMPARE(H, 300);
        QCOMPARE(view->my_animation->frame_list.count(), 2);
        QCOMPARE(my_frame_widget_list->count(), 2);
        QCOMPARE(CurrentFrame(), other->animation->frame_list[1]);
    }

    // Undo/redo act on the shown animation only: each one keeps its own history and its own
    // unsaved-work count.
    void UndoFollowsActiveDocument()
    {
        AnimationDocument *home = view->active_document;
        DocumentRestore restore{view, home};
        AddFrame();
        DrawStick(QPointF(100, 100), QPointF(100, 200));
        AnimationDocument *other = OpenDocument();
        QCOMPARE(other->op_count, 0);
        DrawStick(QPointF(10, 10), QPointF(10, 60));
        QVERIFY(other->op_count > 0);
        const int other_index = other->undo->index();
        const int other_count = other->undo->count();

        view->ActivateDocument(home);
        const int home_ops = home->op_count;
        view->StoreUndo();
        CurrentFrame()->stick_figures[0]->stick_list[0]->my_line.translate(10, 0);
        QCOMPARE(home->op_count, home_ops + 1);
        view->Undo();
        QCOMPARE(CurrentFrame()->stick_figures[0]->stick_list[0]->my_line, QLineF(100, 100, 100, 200));
        view->Redo();
        QCOMPARE(CurrentFrame()->stick_figures[0]->stick_list[0]->my_line, QLineF(110, 100, 110, 200));
        // the parked animation was not touched
        QCOMPARE(other->undo->index(), other_index);
        QCOMPARE(other->undo->count(), other_count);
        QCOMPARE(other->animation->frame_list[0]->stick_figures[0]->stick_list.count(), 1);

        // the relay follows the active stack, and a switch announces the new index
        QSignalSpy relay(view, &MyView::UndoIndexChanged);
        view->ActivateDocument(other);
        QCOMPARE(relay.count(), 1);
        QCOMPARE(relay.takeFirst().at(0).toInt(), other_index);
        view->Undo();
        QCOMPARE(relay.count(), 1);
        QCOMPARE(other->undo->index(), other_index - 1);
    }

    // Everything copied in one animation pastes into another, and stays valid once the source
    // animation is freed: the buffers are pure data held outside the documents. (The Debug build
    // under gdb is what catches a buffer still pointing into the freed animation.)
    void PasteAcrossDocuments()
    {
        AnimationDocument *home = view->active_document;
        DocumentRestore restore{view, home};

        AnimationDocument *source = OpenDocument();
        DrawStick(QPointF(100, 100), QPointF(100, 200));
        DrawStick(QPointF(100, 200), QPointF(150, 250));
        StickFigure *figure = CurrentStickFigure();
        // replicates Widget::on_copyStickFigureBtn_clicked() (widget.cpp)
        delete view->copy_stick_figure_buffer;
        view->copy_stick_figure_buffer = ExtractStickFigureData(*figure);
        view->my_animation->UpdateSelection(figure->stick_list[0]);
        QCOMPARE(view->CopyStickBranch(), QString());
        AddStick();
        StickData *vector_stick = AddVectorStick(QPointF(300, 100), QPointF(300, 200),
                                                 { SquareShape(QPointF(-0.2, 0.1), 0.4, QBrush(Qt::red)) });
        QCOMPARE(view->CopyVectorShapes({ 0 }), 1);
        QList<QPointF> copied_anchors;
        for (const VectorNode &n : vector_stick->vector_shapes[0].nodes)
            copied_anchors << vector_stick->PolygonTransform().map(n.pos);
        StickData *freehand = DrawStick(QPointF(500, 100), QPointF(500, 200));
        freehand->stick_type = StickData::FREEHAND;
        view->EnterDrawMode(freehand, false);
        {
            QPainter painter(view->draw_canvas);
            painter.fillRect(QRect(view->draw_canvas->width() / 2 - 10, view->draw_canvas->height() / 2 - 10, 20, 20), Qt::blue);
        }
        QCOMPARE(view->CopyFreehandLayers({ view->draw_layer }), 1);
        view->ExitDrawMode();
        // replicates Widget::on_cpyFrame_clicked(): the frame copy buffer is pure data
        QList<FrameData *> frame_buffer{ ExtractFrameData(*CurrentFrame()) };
        const int source_figures = CurrentFrame()->stick_figures.count();

        AnimationDocument *target = OpenDocument();
        view->ActivateDocument(home);
        view->DestroyDocument(source); // the source animation is gone before anything is pasted
        QCOMPARE(view->documents.count(), 2);
        view->ActivateDocument(target);

        // figure layer (replicates Widget::on_pasteStickFigureBtn_clicked())
        view->StoreUndo(CMD_SIMPLE);
        StickFigure *pasted = AddStick();
        PopulateLiveStickFigure(pasted, *view->copy_stick_figure_buffer, true, true);
        pasted->Refresh(0);
        for (StickData *s : pasted->stick_list)
            CurrentFrame()->total_sticks.append(s);
        view->AddHandles(pasted);
        QCOMPARE(pasted->stick_list.count(), 2);
        QCOMPARE(pasted->stick_list[1]->my_line, QLineF(100, 200, 150, 250));
        // stick branch, at the end of the pasted figure's last stick
        view->my_animation->UpdateSelection(pasted->stick_list[1]);
        QCOMPARE(view->PasteStickBranch(), QString());
        QCOMPARE(pasted->stick_list.count(), 4);
        // vector shapes, where they were drawn
        AddStick();
        StickData *vector_target = AddVectorStick(QPointF(320, 220), QPointF(260, 140), {});
        QCOMPARE(view->PasteVectorShapes(), QString());
        QCOMPARE(vector_target->vector_shapes.count(), 1);
        for (int i = 0; i < copied_anchors.count(); i++)
            QVERIFY(QLineF(vector_target->PolygonTransform().map(vector_target->vector_shapes[0].nodes[i].pos),
                           copied_anchors[i]).length() < 1e-6);
        // freehand layers
        StickData *freehand_target = DrawStick(QPointF(520, 120), QPointF(560, 200));
        freehand_target->stick_type = StickData::FREEHAND;
        view->EnterDrawMode(freehand_target, false);
        const int layers_before = freehand_target->freehand_layers.size();
        QCOMPARE(view->PasteFreehandLayers(), QString());
        QCOMPARE(freehand_target->freehand_layers.size(), layers_before + 1);
        QVERIFY(!freehand_target->freehand_layers.last().image.isNull());
        view->ExitDrawMode();
        // frames (replicates Widget::on_pasteFrame_clicked() for a block: clones to the undo stack)
        const int frames_before = view->my_animation->frame_list.count();
        QList<FrameData *> snapshots;
        for (FrameData *copied : frame_buffer)
            snapshots.append(copied->Clone());
        view->InsertFrames(frames_before, snapshots);
        QCOMPARE(view->my_animation->frame_list.count(), frames_before + 1);
        QCOMPARE(CurrentFrame()->stick_figures.count(), source_figures);
        QCOMPARE(my_frame_widget_list->count(), frames_before + 1);
        // and the pastes undo like any edit of this animation
        while (view->undo_stack->canUndo())
            view->Undo();
        QCOMPARE(view->my_animation->frame_list.count(), 1);
        qDeleteAll(frame_buffer);
        view->SetTool(NOTOOL);
    }

    // Freeing a parked animation frees its frames and history and touches nothing of the shown
    // one; opening and freeing animations repeatedly does not grow the process (Windows: private
    // bytes; elsewhere the Linux ASan build's leak report covers it). A parked animation has no
    // views or layer groups left (ActivateDocument() freed them): only ~MyView destroys a document
    // that still has views (the active one), covered by ViewDestructorHandlesImageStickWithoutCrash.
    void DestroyingDocumentsFreesThem()
    {
        AnimationDocument *home = view->active_document;
        DocumentRestore restore{view, home};
        auto build = [this]() {
            AnimationDocument *doc = OpenDocument();
            StickData *picture = DrawStick(QPointF(200, 100), QPointF(200, 300));
            picture->stick_type = StickData::IMAGE;
            QImage image(1024, 1024, QImage::Format_ARGB32); // 4 MiB: freed to the OS, so a leak shows
            image.fill(Qt::green);
            picture->SetSingleImage(image, "img");
            picture->view->Refresh(0);
            view->StoreUndo();
            CurrentStickFigure()->layer_options.glow.enabled = true;
            CurrentFrame()->SyncLayerEffects();
            AddFrame(); // the first frame keeps its views off the canvas, until the park frees them
            DrawStick(QPointF(10, 10), QPointF(10, 60));
            return doc;
        };
        AnimationDocument *doc = build();
        QVERIFY(doc->animation->frame_list[0]->stick_figures[0]->layer_group != nullptr
                || doc->animation->frame_list[0]->stick_figures[0]->layer_options.IsActive());
        view->ActivateDocument(home);
        QCOMPARE(LiveViews(doc), 0); // so DestroyDocument() below frees data only
        const int items = scene->items().count();
        const int frame_rows = my_frame_widget_list->count();
        const int layer_rows = my_stick_figure_widget_list->count();
        view->DestroyDocument(doc);
        QCOMPARE(view->documents.count(), 1);
        QCOMPARE(view->documents[0], home);
        QCOMPARE(scene->items().count(), items);
        QCOMPARE(my_frame_widget_list->count(), frame_rows);
        QCOMPARE(my_stick_figure_widget_list->count(), layer_rows);

        view->ActivateDocument(build()); // warm-up: lazily allocated caches settle first
        view->ActivateDocument(home);
        view->DestroyDocument(view->documents.last());
        const qint64 base = BenchPrivateBytes();
        for (int i = 0; i < 20; i++) {
            build();
            view->ActivateDocument(home);
            view->DestroyDocument(view->documents.last());
        }
        const qint64 grown = BenchPrivateBytes() - base;
        QWARN(qPrintable(QString("BENCH document open/close: 20 cycles: proc=%1 KB").arg(grown / 1024)));
        // a leaked animation would keep at least its 4 MiB picture: 20 of them are 80 MiB. Measured
        // growth is ~0, so the limit also catches a leak of ~200 KiB per animation
        QVERIFY2(grown < 4 * 1024 * 1024, qPrintable(QString("process grew by %1 KiB").arg(grown / 1024)));
        QCOMPARE(view->documents.count(), 1);
    }

    // ---- Memory with several animations open (docs/ARCH_LIFETIME_UNDO.md) ----

    // A tab of @p frames frames x @p sticks LINE sticks built as a file load builds it: frame 0
    // drawn, the rest pasted as one block (InsertFrames() -> PopulateLiveFrame(attach=false)), so
    // only the frame on screen has views. Active on return.
    AnimationDocument *OpenBigDocument(int frames, int sticks)
    {
        AnimationDocument *doc = OpenDocument();
        for (int i = 0; i < sticks; i++)
            DrawStick(QPointF(20 + i * 10, 100), QPointF(20 + i * 10, 200));
        FrameData *frame = ExtractFrameData(*CurrentFrame());
        QList<FrameData *> snapshots;
        for (int i = 1; i < frames; i++)
            snapshots.append(frame->Clone());
        delete frame;
        view->InsertFrames(1, snapshots);
        return doc;
    }

    static int LiveViews(const AnimationDocument *doc)
    {
        int views = 0;
        for (Frame *f : doc->animation->frame_list)
            for (StickFigure *S : f->stick_figures)
                for (StickData *s : S->stick_list)
                    views += s->view != nullptr;
        return views;
    }

    // Phase 0 of the memory plan: what the views of visited frames cost, and how long parking and
    // re-entering a big tab takes. Informational (BENCH line); it checks only the setup.
    void BenchTabMemory()
    {
        AnimationDocument *home = view->active_document;
        DocumentRestore restore{view, home};
        AnimationDocument *doc = OpenBigDocument(200, 30);
        QCOMPARE(view->my_animation->frame_list.count(), 200);
        const int views_before = LiveViews(doc);
        const qint64 before_visit = BenchPrivateBytes();
        for (Frame *f : doc->animation->frame_list)
            view->MoveToFrame(f);
        const qint64 visit_bytes = BenchPrivateBytes() - before_visit;
        const int views_visited = LiveViews(doc);
        QCOMPARE(views_visited, 200 * 30);
        QElapsedTimer timer;
        timer.start();
        view->ActivateDocument(home);
        const double park_ms = timer.nsecsElapsed() / 1e6;
        const int views_parked = LiveViews(doc);
        timer.restart();
        view->ActivateDocument(doc);
        const double return_ms = timer.nsecsElapsed() / 1e6;
        QWARN(qPrintable(QString("BENCH tab memory: 200 frames x 30 sticks, visiting all made %1 views: proc=+%2 KB "
                                 "(%3 B per view); park %4 ms (views left in the parked tab: %5), return %6 ms")
                         .arg(views_visited - views_before).arg(visit_bytes / 1024)
                         .arg(visit_bytes / qMax(1, views_visited - views_before))
                         .arg(park_ms, 0, 'f', 2).arg(views_parked).arg(return_ms, 0, 'f', 2)));
    }

    // A parked tab holds no stick views, the state a file load leaves (only the frame on screen has
    // views). On return the shown frame gets them back whole: canvas, handles (a frozen stick's stay
    // hidden), vector depth layers, layer-effect group, selection; any other frame gets them when
    // visited, and edits and multi-frame operations over view-less frames work as after a load.
    void ParkedDocumentReleasesItsViews()
    {
        AnimationDocument *home = view->active_document;
        DocumentRestore restore{view, home};
        AnimationDocument *doc = OpenDocument();
        DrawStick(QPointF(50, 50), QPointF(50, 120));  // frame 0: visited, then left
        AddFrame();
        DrawStick(QPointF(60, 50), QPointF(60, 120));  // frame 1: visited, then left
        AddFrame();                                    // frame 2: the one shown
        Frame *shown = CurrentFrame();
        StickData *line = DrawStick(QPointF(100, 100), QPointF(100, 200));
        StickData *frozen = DrawStick(QPointF(100, 200), QPointF(150, 250));
        frozen->frozen = true;
        frozen->view->SyncHandleVisibility();
        StickFigure *glowing = AddStick();
        StickData *vector_stick = AddVectorStick(QPointF(300, 100), QPointF(300, 200),
                                                 { SquareShape(QPointF(-0.5, 0), 1.0, QBrush(Qt::gray)) });
        vector_stick->vector_shapes[0].depth_offset = 5;
        vector_stick->vector_depth_enabled = true;
        vector_stick->view->SyncShapeLayers();
        QCOMPARE(vector_stick->view->shape_layers.count(), 1);
        glowing->layer_options.glow.enabled = true;
        shown->SyncLayerEffects();
        QVERIFY(glowing->layer_group != nullptr);
        view->my_animation->UpdateSelection(line);
        QList<StickData *> sticks;
        for (Frame *f : doc->animation->frame_list)
            for (StickFigure *S : f->stick_figures)
                sticks += S->stick_list;
        QCOMPARE(LiveViews(doc), sticks.count()); // frames 0 and 1 keep theirs off the canvas

        OpenDocument(); // parks doc
        QCOMPARE(LiveViews(doc), 0);
        QVERIFY(glowing->layer_group == nullptr);
        for (QGraphicsItem *item : scene->items()) {
            if (StickGraphicsItem *stick_view = dynamic_cast<StickGraphicsItem *>(item))
                QVERIFY(!sticks.contains(stick_view->data));
            QVERIFY(dynamic_cast<VectorShapeLayerItem *>(item) == nullptr); // the new tab has no vector stick
            QVERIFY(dynamic_cast<LayerGroupItem *>(item) == nullptr);       // nor layer options
        }

        view->ActivateDocument(doc);
        QCoreApplication::processEvents(); // MyView::QueueLayerSync() rebuilds the group
        QCOMPARE(CurrentFrame(), shown);
        for (StickData *s : shown->total_sticks) {
            QVERIFY(s->view != nullptr);
            QCOMPARE(s->view->scene(), scene);
        }
        QVERIFY(line->view != nullptr && frozen->view != nullptr && vector_stick->view != nullptr);
        QCOMPARE(line->view->stick_handle[0]->scene(), scene);
        QVERIFY(line->view->stick_handle[0]->isVisible());
        QVERIFY(line->view->selected);
        QCOMPARE(frozen->view->stick_handle[0]->scene(), scene);
        QVERIFY(!frozen->view->stick_handle[0]->isVisible());
        QCOMPARE(vector_stick->view->shape_layers.count(), 1);
        QCOMPARE(vector_stick->view->shape_layers[0]->scene(), scene);
        QVERIFY(glowing->layer_group != nullptr);
        QCOMPARE(glowing->layer_group->scene(), scene);
        QCOMPARE(my_stick_figure_widget_list->count(), shown->stick_figures.count());
        QCOMPARE(LiveViews(doc), shown->total_sticks.count()); // only the shown frame

        // a block of frames generated between two view-less frames, and undone
        QCOMPARE(view->GenerateInbetweens(0, 2), QString());
        QCOMPARE(doc->animation->frame_list.count(), 5);
        view->Undo();
        QCOMPARE(doc->animation->frame_list.count(), 3);
        // a frame left in the parked tab gets its views back when visited
        Frame *first = doc->animation->frame_list[0];
        view->MoveToFrame(first);
        for (StickData *s : first->total_sticks) {
            QVERIFY(s->view != nullptr);
            QCOMPARE(s->view->scene(), scene);
        }
        // and an edit of it is one undo step, undone and redone
        view->StoreUndo();
        first->stick_figures[0]->stick_list[0]->my_line.translate(10, 0);
        view->Undo();
        QCOMPARE(CurrentFrame()->stick_figures[0]->stick_list[0]->my_line, QLineF(50, 50, 50, 120));
        view->Redo();
        QCOMPARE(CurrentFrame()->stick_figures[0]->stick_list[0]->my_line, QLineF(60, 50, 60, 120));
        view->SetTool(NOTOOL);
    }

    // Parking frees the views and re-entering builds them again: switching back and forth between
    // two big tabs, every frame visited each time, must not grow the process (a view or a handle
    // leaked per cycle would show at ~2 KB x 2000 views x 30 cycles).
    void TabSwitchMemoryStaysFlat()
    {
        AnimationDocument *home = view->active_document;
        DocumentRestore restore{view, home};
        AnimationDocument *a = OpenBigDocument(100, 20);
        AnimationDocument *b = OpenBigDocument(100, 20);
        auto visit_all = [this]() {
            for (Frame *f : view->my_animation->frame_list)
                view->MoveToFrame(f);
        };
        for (AnimationDocument *doc : { a, b }) { // warm-up: lazily allocated caches settle first
            view->ActivateDocument(doc);
            visit_all();
        }
        const qint64 base = BenchPrivateBytes();
        for (int i = 0; i < 30; i++) {
            view->ActivateDocument(i % 2 == 0 ? a : b);
            visit_all();
        }
        const qint64 grown = BenchPrivateBytes() - base;
        QWARN(qPrintable(QString("BENCH tab switch: 30 switches between two 100x20 tabs, all frames visited: proc=%1 KB")
                         .arg(grown / 1024)));
        QVERIFY2(grown < 8 * 1024 * 1024, qPrintable(QString("process grew by %1 KiB").arg(grown / 1024)));
    }

    // A parked tab drops its onion ghosts (a cache: up to a canvas-sized pixmap per ghost) and
    // renders the same ones again on return.
    void ParkedDocumentDropsOnionGhosts()
    {
        AnimationDocument *home = view->active_document;
        DocumentRestore restore{view, home};
        struct Onion { ~Onion() { onion_skin_sb->setValue(0); } } onion; // runs before restore
        AnimationDocument *doc = OpenDocument();
        DrawStick(QPointF(100, 100), QPointF(100, 300));
        for (int i = 1; i < 4; i++) {
            AddFrame();
            DrawStick(QPointF(100 + 40 * i, 100), QPointF(100 + 40 * i, 300));
        }
        onion_skin_sb->setValue(2);
        view->UpdateOnionSkins(); // frame 3 shown: ghosts of frames 1 and 2
        const QList<Frame *> frames = doc->animation->frame_list;
        QVERIFY(!frames[1]->onion_pixmap.isNull());
        QVERIFY(!frames[2]->onion_pixmap.isNull());
        const QImage ghost = frames[2]->onion_pixmap.toImage();

        // parks doc into a tab without frames, as File > Open does before the load: no frame is
        // entered there, so the park itself must take the ghost items off the canvas
        view->ActivateDocument(view->NewDocument());
        QVERIFY(view->onion_skins.isEmpty()); // deleted, so off the canvas too
        for (Frame *f : frames) {
            QVERIFY(f->onion_pixmap.isNull());
            QVERIFY(f->onion_dirty);
        }

        view->ActivateDocument(doc);
        QVERIFY(!frames[1]->onion_pixmap.isNull());
        QCOMPARE(frames[2]->onion_pixmap.toImage(), ghost);
        QVERIFY(frames[0]->onion_pixmap.isNull()); // out of range
        QCOMPARE(view->onion_skins.count(), 2);
        for (QGraphicsPixmapItem *item : view->onion_skins)
            QCOMPARE(item->scene(), scene);
    }

    // ImageExport::PreviewBudgetScale(): the playback previews of a long or large animation are
    // scaled down until they all fit the budget; a set that fits keeps the full size.
    void PreviewBudgetScaleFitsBudget()
    {
        const qint64 budget = qint64(1) << 30;
        QCOMPARE(ImageExport::PreviewBudgetScale(10, 1920, 1080, budget), 1.0);
        QCOMPARE(ImageExport::PreviewBudgetScale(0, 1920, 1080, budget), 1.0);
        const qreal s240 = ImageExport::PreviewBudgetScale(240, 1920, 1080, budget);
        QVERIFY(s240 < 1.0);
        QVERIFY(240.0 * qRound(1920 * s240) * qRound(1080 * s240) * 4 <= budget * 1.01); // pixel rounding
        QVERIFY(ImageExport::PreviewBudgetScale(600, 1920, 1080, budget) < s240);
    }

    // A playback preview over its memory budget is rendered smaller (blurrier), stays under the
    // budget while it is held, and MySleeper::StartPlaying()'s scale-back still covers the canvas.
    void PreviewStaysUnderItsBudget()
    {
        AnimationDocument *home = view->active_document;
        DocumentRestore restore{view, home};
        struct Restore {
            qint64 budget = ImageExport::preview_budget;
            QPen pen = V->my_pen;
            ~Restore() { ImageExport::preview_budget = budget; V->my_pen = pen; }
        } saved;
        // bounded: a render stuck past the QVERIFY below is leaked, never waited on forever
        // (the suite would hang) nor deleted while running (~QThread aborts)
        struct Reap { ImageExport *e; ~Reap() { if (e->wait(5000)) delete e; } };
        OpenDocument();
        W = 1920; H = 1080; // this tab's canvas (DocumentRestore gives home its own back)
        my_rect->setRect(0, 0, W, H);
        view->setTransform(QTransform()); // 100%: without the budget, every preview is full size
        view->my_pen = QPen(Qt::black, 20);
        DrawStick(QPointF(960, 200), QPointF(960, 900));
        FrameData *frame = ExtractFrameData(*CurrentFrame());
        QList<FrameData *> snapshots;
        for (int i = 1; i < 40; i++)
            snapshots.append(frame->Clone());
        delete frame;
        view->InsertFrames(1, snapshots);
        const qint64 budget = 64 * 1024 * 1024; // 40 full-size frames would take 316 MiB
        ImageExport::preview_budget = budget;

        const qint64 base = BenchPrivateBytes();
        Reap preview{ new ImageExport(nullptr, "", PREVIEW) };
        preview.e->start();
        QVERIFY(preview.e->wait(60000));
        const qint64 grown = BenchPrivateBytes() - base;
        const qreal k = preview.e->preview_scale;
        QCOMPARE(k, ImageExport::PreviewBudgetScale(40, 1920, 1080, budget));
        QCOMPARE(preview.e->preview_frames.count(), 40);
        qint64 held = 0;
        for (const QImage &shown : preview.e->preview_frames)
            held += shown.sizeInBytes();
        QWARN(qPrintable(QString("BENCH preview: 40 frames of 1920x1080 at 100%: scale %1, held %2 KB, proc=+%3 KB")
                         .arg(k, 0, 'f', 3).arg(held / 1024).arg(grown / 1024)));
        QVERIFY(held <= budget * 1.01);
        QVERIFY2(grown < budget + 16 * 1024 * 1024, qPrintable(QString("process grew by %1 KiB").arg(grown / 1024)));

        const QImage last = preview.e->preview_frames.last();
        QVERIFY(qGray(last.pixel(qRound(960 * k), qRound(550 * k))) < 64);  // the stick
        QVERIFY(qGray(last.pixel(qRound(400 * k), qRound(550 * k))) > 192); // the background
        QGraphicsPixmapItem shown(QPixmap::fromImage(last));
        shown.setScale(1.0 / k);
        QVERIFY(qAbs(shown.sceneBoundingRect().width() - W) <= 1 / k + 1);
        QVERIFY(qAbs(shown.sceneBoundingRect().height() - H) <= 1 / k + 1);
    }

    // A frame copied right after a stick was drawn (no StoreUndo() in between, as the frame copy
    // button or a save do) keeps every stick: the live `order` and num_of_items lag the last drawn
    // stick until UpdateFrameOrder(), so ExtractFrameData() numbers the copies itself (the paste,
    // undo and file reader rebuild the z-order list from them), and MyView::EnterFrame() attaches
    // all of total_sticks.
    void FrameCopiedRightAfterDrawingKeepsEveryStick()
    {
        AddFrame();
        DrawStick(QPointF(100, 100), QPointF(100, 200));
        DrawStick(QPointF(200, 100), QPointF(200, 200));
        DrawStick(QPointF(300, 100), QPointF(300, 200));
        QVERIFY(CurrentFrame()->num_of_items < CurrentFrame()->total_sticks.count()); // the lag
        // a stick not in total_sticks yet (a TEXT stick while its text dialog runs, MyView::
        // mousePressEvent()) is copied once, on top: it never shares slot 0 with another
        StickData *unlisted = CurrentFrame()->total_sticks.takeLast();
        QScopedPointer<FrameData> pending(ExtractFrameData(*CurrentFrame()));
        CurrentFrame()->total_sticks.append(unlisted); // back before any check can return
        QCOMPARE(pending->total_sticks.count(), 3);
        for (int i = 0; i < pending->total_sticks.count(); i++)
            QCOMPARE(pending->total_sticks[i]->order, i);
        QCOMPARE(pending->total_sticks.last(), pending->stick_figures[0]->stick_list.last());
        FrameData *copied = ExtractFrameData(*CurrentFrame());
        QCOMPARE(copied->num_of_items, 3);
        for (int i = 0; i < copied->total_sticks.count(); i++)
            QCOMPARE(copied->total_sticks[i]->order, i); // what the file writer streams
        const int paste_at = CurrentFrame()->frame_number + 1;
        view->InsertFrames(paste_at, { copied }); // owned by the undo step
        Frame *pasted = view->my_animation->frame_list[paste_at];
        view->MoveToFrame(pasted);
        const QList<StickData *> sticks = pasted->stick_figures[0]->stick_list;
        QCOMPARE(sticks.count(), 3);
        QCOMPARE(pasted->total_sticks.count(), 3);
        for (StickData *s : sticks) {
            QVERIFY(pasted->total_sticks.contains(s)); // none lost, so none doubled
            QVERIFY(s->view != nullptr);
            QCOMPARE(s->view->scene(), scene);
        }
    }

    // The mode tools' palette (toolpalette.h): two rows filled column by column, in the order the tools were
    // added, whose buttons shrink together with their icons when the height or the width is short.
    void ToolPaletteKeepsTwoRowsAndShrinksItsButtons()
    {
        QWidget host;
        host.resize(900, 200);
        ToolPalette palette("testToolPalette");
        palette.setParent(&host);
        QList<QToolButton *> buttons;
        for (int i = 0; i < 19; i++) { // an odd count: the last column is half full
            buttons << NewIconButton(nullptr, QIcon(), QString(), QString(), ToolPalette::BUTTON);
            palette.AddTool(buttons.last());
        }
        QCOMPARE(palette.sizeHint(), QSize(10 * 43 - 1, 2 * 43 - 1));
        host.show();
        auto check = [&](const QSize &size, int side) {
            palette.resize(size);
            QCoreApplication::processEvents();
            for (int i = 0; i < buttons.size(); i++) {
                QCOMPARE(buttons[i]->geometry(),
                         QRect((i / 2) * (side + 1), (i % 2) * (side + 1), side, side));
                QCOMPARE(buttons[i]->iconSize(), QSize(side - 6, side - 6));
            }
        };
        check(palette.sizeHint(), 42);
        check(QSize(800, 57), 28);                         // short
        check(QSize(10 * 31 - 1, 85), 30);                 // narrow
        check(palette.minimumSizeHint() - QSize(9, 9), 25); // never below the minimum
        check(palette.sizeHint(), 42);                     // and back
    }

    // The colour schemes (theme.cpp): a widget with its own stylesheet follows a switch, and its text is readable
    void ColorSchemeReachesEveryWidget()
    {
        struct Restore {
            QPalette palette = QApplication::palette();
            ~Restore() { qApp->setStyleSheet(QString()); QApplication::setPalette(palette); }
        } restore;
        auto luminance = [](const QColor &c) {
            auto linear = [](double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
            return 0.2126 * linear(c.redF()) + 0.7152 * linear(c.greenF()) + 0.0722 * linear(c.blueF());
        };
        QWidget host;
        host.resize(60, 60);
        QLabel plain(&host), styled(&host);
        plain.setGeometry(0, 0, 30, 30);
        styled.setGeometry(30, 30, 30, 30);
        styled.setStyleSheet("QLabel { background: palette(button); }");
        QList<QRgb> backgrounds;
        for (int scheme : { SCHEME_DARK, SCHEME_LIGHT, SCHEME_MIDTONE, SCHEME_DARK }) {
            ApplyColorScheme(scheme);
            const QImage shown = host.grab().toImage();
            const QPalette palette = QApplication::palette();
            QCOMPARE(shown.pixelColor(15, 15), palette.color(QPalette::Window));
            QCOMPARE(shown.pixelColor(45, 45), palette.color(QPalette::Button));
            backgrounds << shown.pixel(15, 15);
            // 3.5: the dark scheme's text on its green selection, as designed, is 3.9
            for (QPalette::ColorRole role : { QPalette::Window, QPalette::Button, QPalette::Base, QPalette::Highlight }) {
                const double a = luminance(palette.color(QPalette::WindowText)), b = luminance(palette.color(role));
                QVERIFY2((qMax(a, b) + 0.05) / (qMin(a, b) + 0.05) >= 3.5, qPrintable(QString("scheme %1 role %2").arg(scheme).arg(role)));
            }
        }
        QCOMPARE(backgrounds.last(), backgrounds.first());
        QCOMPARE(QSet<QRgb>(backgrounds.begin(), backgrounds.end()).size(), int(SCHEME_COUNT));
    }

    // A literal colour in a form or in the app stylesheet would stay the same in every scheme: name a palette role
    void FormsUseNoLiteralInterfaceColors()
    {
        const QDir repo(QStringLiteral(TESTS_SOURCE_DIR "/.."));
        QStringList files = { repo.filePath("resources/theme.qss") };
        const QFileInfoList forms = QDir(repo.filePath("ui")).entryInfoList({ "*.ui" });
        QVERIFY(!forms.isEmpty());
        for (const QFileInfo &form : forms)
            files << form.filePath();
        const QRegularExpression literal("(color|background|border)[^;:{}]*:[^;{}]*(#[0-9a-f]{3}|rgba?\\(|hsva?\\(|hsla?\\()",
                                         QRegularExpression::CaseInsensitiveOption);
        for (const QString &path : files) {
            QFile file(path);
            QVERIFY(file.open(QIODevice::ReadOnly));
            const QRegularExpressionMatch found = literal.match(QString::fromUtf8(file.readAll()));
            QVERIFY2(!found.hasMatch(), qPrintable(path + ": " + found.captured()));
        }
    }

    // the keys SAM had before they could be changed, alternatives and held modifiers included
    void ShortcutsDefaultToTheOriginalKeys()
    {
        const auto press = [](int key, Qt::KeyboardModifiers held = Qt::NoModifier){
            const QKeyEvent event(QEvent::KeyPress, key, held);
            return ShortcutOf(&event);
        };
        QCOMPARE(press(Qt::Key_Delete), int(SC_DELETE));
        QCOMPARE(press(Qt::Key_Cancel), int(SC_DELETE));
        QCOMPARE(press(Qt::Key_Delete, Qt::ControlModifier), int(SC_DELETE));
        QCOMPARE(press(Qt::Key_Escape), int(SC_CANCEL));
        QCOMPARE(press(Qt::Key_Return), int(SC_FINISH));
        QCOMPARE(press(Qt::Key_Enter, Qt::KeypadModifier), int(SC_FINISH));
        QCOMPARE(press(Qt::Key_Space, Qt::ShiftModifier), int(SC_DRAG_SELECTION));
        QCOMPARE(press(Qt::Key_D, Qt::ControlModifier), int(SC_DESELECT_PIXELS));
        QCOMPARE(press(Qt::Key_D), -1);
        QCOMPARE(ShortcutKeys(SC_BRUSH), QList<QKeySequence>{ QKeySequence("B") });
        QCOMPARE(ShortcutKeys(SC_ERASER), QList<QKeySequence>{ QKeySequence("E") });
        QCOMPARE(ShortcutKeys(SC_CLOSE_ANIMATION), QList<QKeySequence>{ QKeySequence("Ctrl+W") });
        QCOMPARE(ShortcutKeys(SC_USER_MANUAL), QList<QKeySequence>{ QKeySequence("F1") });
        for(const auto &pair : { qMakePair(SC_UNDO, QKeySequence::Undo), qMakePair(SC_REDO, QKeySequence::Redo) })
            for(const QKeySequence &key : QKeySequence::keyBindings(pair.second))
                QCOMPARE(ShortcutKeys(pair.first).count(key), 1);
        QVERIFY(ShortcutsToJson().isEmpty()); // only changes are saved
    }

    // config.json survives an update: a change is kept only while its action still has the default it replaced
    void SavedShortcutsSurviveAnUpdateOnlyIfTheDefaultIsTheSame()
    {
        struct Restore { ~Restore(){ ShortcutsFromJson({}); } } restore;
        const auto entry = [](const char *key, const char *made_on){ return QJsonObject{ { "key", key }, { "default", made_on } }; };
        const auto key_of = [](ShortcutId id){ return ShortcutKeys(id).first().toString(QKeySequence::PortableText); };

        const QJsonObject kept{ { "undo", entry("Ctrl+U", "Ctrl+Z") } };
        ShortcutsFromJson(kept);
        QCOMPARE(ShortcutKeys(SC_UNDO), QList<QKeySequence>{ QKeySequence("Ctrl+U") });
        QCOMPARE(ShortcutsToJson(), kept); // round trip

        ShortcutsFromJson({ { "undo", entry("Ctrl+U", "Ctrl+J") },     // the default was another one
                            { "goneAction", entry("X", "Y") },         // the action no longer exists
                            { "eraser", entry("not a key", "E") },
                            { "delete", entry("Ctrl+K, Ctrl+X", "Del") }, // a canvas key cannot be a sequence
                            { "brush", entry("P", "B") } });
        QCOMPARE(key_of(SC_UNDO), QString("Ctrl+Z"));
        QCOMPARE(key_of(SC_ERASER), QString("E"));
        QCOMPARE(key_of(SC_DELETE), QString("Del"));
        QCOMPARE(key_of(SC_BRUSH), QString("P"));

        // swapped keys do not clash
        ShortcutsFromJson({ { "brush", entry("E", "B") }, { "eraser", entry("B", "E") } });
        QCOMPARE(key_of(SC_BRUSH), QString("E"));
        QCOMPARE(key_of(SC_ERASER), QString("B"));

        // the key of an action this version has: back to the default, and so is the change that took that default
        ShortcutsFromJson({ { "undo", entry("B", "Ctrl+Z") }, { "redo", entry("Ctrl+Z", "Ctrl+Y") } });
        QCOMPARE(key_of(SC_UNDO), QString("Ctrl+Z"));
        QCOMPARE(key_of(SC_REDO), QString("Ctrl+Y"));
    }

    void ShortcutsPageChangesRefusesAClashAndResets()
    {
        struct Restore { ~Restore(){ ShortcutsFromJson({}); } } restore;
        QAction action;
        BindShortcut(SC_CLOSE_ANIMATION, &action);
        QPushButton ok;
        ShortcutsPage page(&ok);
        auto *close = page.findChild<QKeySequenceEdit*>("closeAnimationShortcutEdit");
        auto *cancel = page.findChild<QKeySequenceEdit*>("cancelShortcutEdit");
        auto *reset = page.findChild<QPushButton*>("resetShortcutsBtn");
        QVERIFY(close && cancel && reset);

        QTest::keyClick(close, Qt::Key_F4, Qt::ControlModifier); // typed, not set: one key ends the recording
        QCOMPARE(close->keySequence(), QKeySequence("Ctrl+F4"));
        QTest::keyClick(cancel, Qt::Key_Return); // the second default key of "finish"
        QVERIFY(!ok.isEnabled());
        QTest::keyClick(cancel, Qt::Key_Q);
        QVERIFY(ok.isEnabled());
        QCOMPARE(action.shortcut(), QKeySequence("Ctrl+W")); // nothing changes before Apply()
        page.Apply();
        QCOMPARE(action.shortcut(), QKeySequence("Ctrl+F4"));
        QCOMPARE(ShortcutsToJson().size(), 2);

        // the canvas follows: Q cancels a half-drawn IK chain, Esc no longer does
        StickData *master, *child, *grandchild;
        BuildIkChainFixture(&master, &child, &grandchild);
        view->resize(800, 600);
        view->SetTool(DRAW_IK);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(QPointF(100, 100)));
        QTest::keyClick(view, Qt::Key_Escape);
        QCOMPARE(master->ik_role, (qint32)StickData::IK_START);
        QTest::keyClick(view, Qt::Key_Q);
        QCOMPARE(master->ik_role, (qint32)StickData::IK_NONE);
        view->SetTool(NOTOOL);

        reset->click();
        QCOMPARE(close->keySequence(), QKeySequence("Ctrl+W"));
        QCOMPARE(action.shortcut(), QKeySequence("Ctrl+F4")); // Cancel in the dialog would keep it
        page.Apply();
        QCOMPARE(action.shortcut(), QKeySequence("Ctrl+W"));
        QVERIFY(ShortcutsToJson().isEmpty());

        QTest::keyClick(page.findChild<QKeySequenceEdit*>("finishShortcutEdit"), Qt::Key_Return);
        page.Apply();
        QCOMPARE(ShortcutKeys(SC_FINISH).size(), 2); // choosing one default key keeps the other
    }

    void TooltipsNameTheCurrentKeys()
    {
        struct Restore { ~Restore(){ ShortcutsFromJson({}); } } restore;
        QWidget root;
        QLabel *plain = new QLabel(&root), *rich = new QLabel(&root), *other = new QLabel(&root);
        QLabel held("{editPoints}+drag moves points"); // no parent, as the Edit tab's panels; a text, not a tooltip
        plain->setToolTip("Brush ({brush}), {cancel} leaves");
        rich->setToolTip("<html><p>Undo ({undo})</p></html>");
        other->setToolTip("no {key} here");
        BindShortcutTexts();
        QCOMPARE(held.text(), QString("Ctrl+drag moves points"));
        QCOMPARE(plain->toolTip(), QString("Brush (B), Esc leaves"));
        ShortcutsFromJson({ { "brush", QJsonObject{ { "key", "P" }, { "default", "B" } } },
                            { "undo", QJsonObject{ { "key", "<" }, { "default", "Ctrl+Z" } } } });
        QCOMPARE(plain->toolTip(), QString("Brush (P), Esc leaves"));
        QCOMPARE(rich->toolTip(), QString("<html><p>Undo (&lt;)</p></html>"));
        QCOMPARE(other->toolTip(), QString("no {key} here"));

        // a misspelled {name} would be shown as it is
        QFile form(QStringLiteral(TESTS_SOURCE_DIR "/../ui/widget.ui"));
        QVERIFY(form.open(QIODevice::ReadOnly));
        const QString text = QString::fromUtf8(form.readAll());
        auto names = QRegularExpression("\\{\\w+\\}").globalMatch(text);
        QVERIFY(names.hasNext());
        while(names.hasNext()){
            QLabel *label = new QLabel(&root);
            label->setToolTip(names.next().captured());
            BindShortcutTexts();
            QVERIFY2(!label->toolTip().startsWith('{'), qPrintable(label->toolTip()));
        }
    }

    // other Ctrl/Shift/Alt keys: the canvas follows, the old ones no longer do it
    void HeldKeysFollowTheSettings()
    {
        struct Restore { ~Restore(){ ShortcutsFromJson({}); } } restore;
        const auto entry = [](const char *key, const char *made_on){ return QJsonObject{ { "key", key }, { "default", made_on } }; };
        const QJsonObject keys{ { "editPoints", entry("Alt", "Ctrl") }, { "removeFromSelection", entry("Ctrl", "Alt") },
                                { "breakCurve", entry("Ctrl", "Alt") }, { "deletePoint", entry("Ctrl+Shift", "Alt") } };
        ShortcutsFromJson(keys);
        QCOMPARE(ShortcutsToJson(), keys);
        QVERIFY(IsHeld(HK_DELETE_POINT, Qt::ControlModifier | Qt::ShiftModifier));
        QVERIFY(!IsHeld(HK_DELETE_POINT, Qt::ControlModifier));

        AddFrame();
        view->resize(800, 600);
        view->SetTool(DRAWMULTI);
        auto click = [this](QPointF p, Qt::KeyboardModifiers mods = Qt::NoModifier) {
            QTest::mouseClick(view->viewport(), Qt::LeftButton, mods, view->mapFromScene(p));
        };
        for(int x : { 300, 400, 500, 600 })
            click(QPointF(x, 300));
        QTest::keyClick(view, Qt::Key_Return);
        StickData *line = CurrentStickFigure()->stick_list.last();
        QCOMPARE(line->view->SceneVertices().count(), 4);
        click(QPointF(400, 300), Qt::AltModifier); // no longer deletes
        QCOMPARE(line->view->SceneVertices().count(), 4);
        click(QPointF(400, 300), Qt::ControlModifier | Qt::ShiftModifier);
        QCOMPARE(line->view->SceneVertices().count(), 3);

        view->SetTool(NOTOOL);
        click(QPointF(500, 300), Qt::AltModifier);
        QCOMPARE(line->view->selected_vertices.count(), 1);
        click(QPointF(600, 300), Qt::AltModifier | Qt::ShiftModifier); // "edit" combined with "add"
        QCOMPARE(line->view->selected_vertices.count(), 2);
    }

    // two held keys of one tool cannot share a modifier, in the dialog or after an update
    void HeldKeysOfOneToolNeverOverlap()
    {
        struct Restore { ~Restore(){ ShortcutsFromJson({}); } } restore;
        QPushButton ok;
        ShortcutsPage page(&ok);
        const auto combo = [&page](const char *name){ return page.findChild<QComboBox*>(QString(name) + "ShortcutCombo"); };
        for(const char *name : { "editPoints", "addToSelection", "removeFromSelection", "deletePoint", "snap", "breakCurve",
                                 "keepShape", "rigidChain", "brushSize", "brushOpacity", "morphChain" })
            QVERIFY2(combo(name), name);
        combo("brushSize")->setCurrentText("Ctrl+Alt"); // Alt is the brush opacity
        QVERIFY(!ok.isEnabled());
        combo("brushOpacity")->setCurrentText("Shift");
        QVERIFY(ok.isEnabled()); // Ctrl edits points with other tools: no clash
        page.Apply();
        QVERIFY(IsHeld(HK_BRUSH_SIZE, Qt::ControlModifier | Qt::AltModifier));
        QVERIFY(!IsHeld(HK_BRUSH_SIZE, Qt::ControlModifier));
        QCOMPARE(ShortcutsToJson().size(), 2);
        page.findChild<QPushButton*>("resetShortcutsBtn")->click();
        page.Apply();
        QVERIFY(ShortcutsToJson().isEmpty());

        const auto entry = [](const char *key, const char *made_on){ return QJsonObject{ { "key", key }, { "default", made_on } }; };
        ShortcutsFromJson({ { "brushSize", entry("Alt", "Ctrl") },   // the key of the brush opacity
                            { "snap", entry("Alt", "Ctrl") },        // the default was another one
                            { "morphChain", entry("Meta", "Ctrl") }, // not a choice
                            { "rigidChain", entry("Shift", "Ctrl") } });
        QCOMPARE(ShortcutsToJson(), (QJsonObject{ { "rigidChain", entry("Shift", "Ctrl") } }));
    }
};

QTEST_MAIN(TestCharacterization)
#include "tst_characterization.moc"
