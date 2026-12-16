// Definitions for the globals that in the app live in widget.cpp / mymainwindow.cpp, which are
// not linked into the test binary. Types must match the app's definitions exactly (they link by
// name only). The widget pointers are instantiated by the fixture in tst_characterization.cpp.
#include <QGraphicsScene>
#include <QGraphicsRectItem>
#include <QImage>
#include <QTabWidget>
#include "uiItems.h"
#include "myview.h"

// --- owned by widget.cpp in the app ---
QGraphicsScene *scene = nullptr;
QGraphicsRectItem *my_rect = nullptr;
QGraphicsRectItem *limit_rect = nullptr;
MyView *V = nullptr;
qint32 W = 720;
qint32 H = 480;
int handle_size = 10;
int auto_save_interval = 50;
float zoom_lvl = 1;
QImage *image_draw_buffer = nullptr;
QString image_name_buffer;
// play_back è diventato un membro di MyView; render_flag/load_file erano write-only
// e sono stati eliminati dal flag sweep (come nell'app)

// --- owned by mymainwindow.cpp in the app ---
class ImageExport;
ImageExport *exporter = nullptr; // read by controlserver.cpp's `wait`; no export runs in the tests

// --- uiItems.h externs (owned by widget.cpp in the app) ---
QSpinBox *fps_spin_box = nullptr;
QSlider *img_rotation_slider = nullptr;
QSpinBox *onion_skin_sb = nullptr;
QSpinBox *img_h_offset_spinbox = nullptr;
QSpinBox *img_v_offset_spinbox = nullptr;
QSpinBox *img_width_spinbox = nullptr;
QSpinBox *img_height_spinbox = nullptr;
QSpinBox *img_rotation_spinbox = nullptr;
QSpinBox *pen_opacity_spinbox = nullptr;
QSpinBox *brush_opacity_spinbox = nullptr;
QDoubleSpinBox *elongate_spinbox = nullptr;
QSlider *pen_opacity_slider = nullptr;
QSlider *brush_opacity_slider = nullptr;
QSlider *depth_slider = nullptr;
QSpinBox *stick_figure_scale_spinbox = nullptr;
QSpinBox *stick_figure_rotation_spinbox = nullptr;
QDoubleSpinBox *depth_spinbox = nullptr;
QListWidget *my_stick_figure_widget_list = nullptr;
QListWidget *my_frame_widget_list = nullptr;
QListWidget *my_library_list_widget = nullptr;
QListWidget *my_current_library_widget = nullptr;
QLabel *dbg_lbl = nullptr;
QSlider *img_h_offset_slider = nullptr;
QSlider *img_v_offset_slider = nullptr;
QSlider *img_width_slider = nullptr;
QSlider *img_height_slider = nullptr;
QSlider *taper_w_slider = nullptr;
QSlider *advanced_rect_slider = nullptr;
QSlider *edit_line_thickness_slider = nullptr;
QSlider *taper_h_slider = nullptr;
QCheckBox *hard_top_check = nullptr;
QCheckBox *hard_bottom_check = nullptr;
AdvancedTab *advanced_rect_tab = nullptr;
QTabWidget *my_tab_widget = nullptr;
QWidget *advanced_img_tab = nullptr;
QWidget *advanced_transform_tab = nullptr;
std::function<void(StickData *)> refresh_transform_panel;   // vuota: nessun pannello nei test
QWidget *advanced_draw_tab = nullptr;    // il tab draw mode non è esercitato dai test (UpdateTab non è chiamata con FREEHAND)
QWidget *advanced_vertex_tab = nullptr;
QWidget *advanced_text_tab = nullptr;     // il pannello testo non è esercitato dai test
std::function<void(StickData *)> refresh_text_panel; // nullo: UpdateSliders() lo salta
QWidget *advanced_vector_tab = nullptr;  // no vector panel in the tests: UpdateTab() skips it when null
std::function<void(StickData *)> refresh_vector_panel; // empty: UpdateSliders() skips it
std::function<void(StickData *)> refresh_freehand_panel; // empty: UpdateSliders() skips it
QWidget *advanced_ik_tab = nullptr;      // the IK tab is not exercised by the tests (UpdateSliders skips it when null)
QCheckBox *ik_active_check = nullptr;
QCheckBox *ik_independent_check = nullptr;
QCheckBox *ik_stop_check = nullptr;
QCheckBox *ik_reverse_bend_check = nullptr;
QWidget *variations_tab = nullptr;       // null in the tests, like library_tab
QWidget *library_tab = nullptr;          // nullo nei test: la guardia in UpdateTab() confronta puntatori e non trova mai match, comportamento invariato
QWidget *vertex_width_row = nullptr;
QSlider *vertex_width_slider = nullptr;
QSlider *vertex_curve_slider = nullptr;
AdvancedLineWidget *advanced_line_tab = nullptr;
AdvancedCircleWidget *advanced_circle_tab = nullptr;
AdvancedTaperWidget *advanced_taper_tab = nullptr;
QSpinBox *line_edit_thickness_width_spinbox = nullptr;
QSlider *circle_squash_slider = nullptr;
QSpinBox *circle_squash_spinbox = nullptr;
QComboBox *convert_type_combo = nullptr; // nullo: UpdateTab() non sposta la riga "Convert to"
QComboBox *fill_type_combo = nullptr;    // nulli: UpdateSliders() salta il blocco che li disabilita
QComboBox *stroke_type_combo = nullptr;
QCheckBox *brush_follows_check = nullptr; // idem
QCheckBox *texture_tiled_check = nullptr; // idem
QCheckBox *fill_texture_arrow_check = nullptr;   // idem
QCheckBox *stroke_texture_arrow_check = nullptr; // idem
QDir temp_render_folder;
QDir my_animations_folder;
QDir my_stick_figures_folder;
