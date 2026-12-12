/*
 * libmustang_osk_tune.so — Clean GTK3 LD_PRELOAD tuner for phosh-osk-stub.
 *
 * Works together with /usr/local/bin/phosh-osk-stub-tall (row height 50.0 -> 68.0 px):
 * 1) PosOskWidget: sets height-request = MUSTANG_OSK_HEIGHT (default 276 logical px
 *    for 4 rows * 68px = 272px, +36% taller keys!).
 * 2) HdyDeck: sets valign = FILL and margin-bottom = MUSTANG_OSK_BOTTOM_CHIN (default
 *    44 logical px = 110 physical px solid dark chin raising keys off bottom edge).
 * 3) PosCompletionBar: disables homogeneous=TRUE on its candidate GtkBox and disables
 *    Pango ellipsize on candidate GtkLabels so multi-character Chinese phrases never
 *    truncate with "...".
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct _GTypeClass { size_t g_type; } GTypeClass;
typedef struct _GTypeInstance { GTypeClass *g_class; } GTypeInstance;
typedef struct _GValue { size_t g_type; uint64_t data[2]; } GValue;
typedef struct _GList { void *data; struct _GList *next; struct _GList *prev; } GList;

typedef void (*gtk_widget_show_fn)(void *widget);
typedef void (*gtk_widget_set_size_request_fn)(void *widget, int width, int height);
typedef void (*gtk_widget_set_valign_fn)(void *widget, int align);
typedef void (*gtk_widget_set_vexpand_fn)(void *widget, int expand);
typedef void (*gtk_widget_set_margin_bottom_fn)(void *widget, int margin);
typedef void (*gtk_box_set_homogeneous_fn)(void *box, int homogeneous);
typedef void (*gtk_label_set_ellipsize_fn)(void *label, int mode);
typedef void *(*gtk_widget_get_parent_fn)(void *widget);
typedef GList *(*gtk_container_get_children_fn)(void *container);
typedef void (*g_list_free_fn)(GList *list);
typedef const char *(*g_type_name_fn)(size_t type);
typedef void (*g_object_set_property_fn)(void *obj, const char *name, const GValue *value);
typedef void (*g_value_set_enum_fn)(GValue *value, int v_enum);
typedef void (*g_value_set_boolean_fn)(GValue *value, int v_bool);
typedef int (*g_value_get_enum_fn)(const GValue *value);
typedef int (*g_value_get_boolean_fn)(const GValue *value);
typedef void (*g_object_set_valist_fn)(void *obj, const char *first_prop, va_list var_args);

static gtk_widget_show_fn real_show = NULL;
static gtk_widget_show_fn real_show_all = NULL;
static gtk_widget_set_size_request_fn real_set_size_request = NULL;
static gtk_widget_set_valign_fn real_set_valign = NULL;
static gtk_widget_set_vexpand_fn real_set_vexpand = NULL;
static gtk_widget_set_margin_bottom_fn real_set_margin_bottom = NULL;
static gtk_box_set_homogeneous_fn real_set_homogeneous = NULL;
static gtk_label_set_ellipsize_fn real_label_set_ellipsize = NULL;
static gtk_widget_get_parent_fn real_get_parent = NULL;
static gtk_container_get_children_fn real_get_children = NULL;
static g_list_free_fn real_list_free = NULL;
static g_type_name_fn real_g_type_name = NULL;
static g_object_set_property_fn real_set_property = NULL;
static g_value_set_enum_fn real_value_set_enum = NULL;
static g_value_set_boolean_fn real_value_set_boolean = NULL;
static g_value_get_enum_fn real_value_get_enum = NULL;
static g_value_get_boolean_fn real_value_get_boolean = NULL;
static g_object_set_valist_fn real_g_object_set_valist = NULL;

static int osk_height = 276;
static int bottom_chin = 44;
static int debug_log = 0;

static void resolve_syms(void) {
    if (!real_show) real_show = dlsym(RTLD_NEXT, "gtk_widget_show");
    if (!real_show_all) real_show_all = dlsym(RTLD_NEXT, "gtk_widget_show_all");
    if (!real_set_size_request) real_set_size_request = dlsym(RTLD_NEXT, "gtk_widget_set_size_request");
    if (!real_set_valign) real_set_valign = dlsym(RTLD_NEXT, "gtk_widget_set_valign");
    if (!real_set_vexpand) real_set_vexpand = dlsym(RTLD_NEXT, "gtk_widget_set_vexpand");
    if (!real_set_margin_bottom) real_set_margin_bottom = dlsym(RTLD_NEXT, "gtk_widget_set_margin_bottom");
    if (!real_set_homogeneous) real_set_homogeneous = dlsym(RTLD_NEXT, "gtk_box_set_homogeneous");
    if (!real_label_set_ellipsize) real_label_set_ellipsize = dlsym(RTLD_NEXT, "gtk_label_set_ellipsize");
    if (!real_get_parent) real_get_parent = dlsym(RTLD_NEXT, "gtk_widget_get_parent");
    if (!real_get_children) real_get_children = dlsym(RTLD_NEXT, "gtk_container_get_children");
    if (!real_list_free) real_list_free = dlsym(RTLD_NEXT, "g_list_free");
    if (!real_g_type_name) real_g_type_name = dlsym(RTLD_NEXT, "g_type_name");
    if (!real_set_property) real_set_property = dlsym(RTLD_NEXT, "g_object_set_property");
    if (!real_value_set_enum) real_value_set_enum = dlsym(RTLD_NEXT, "g_value_set_enum");
    if (!real_value_set_boolean) real_value_set_boolean = dlsym(RTLD_NEXT, "g_value_set_boolean");
    if (!real_value_get_enum) real_value_get_enum = dlsym(RTLD_NEXT, "g_value_get_enum");
    if (!real_value_get_boolean) real_value_get_boolean = dlsym(RTLD_NEXT, "g_value_get_boolean");
    if (!real_g_object_set_valist) real_g_object_set_valist = dlsym(RTLD_NEXT, "g_object_set_valist");
}

__attribute__((constructor))
static void init_tune(void) {
    const char *env_h = getenv("MUSTANG_OSK_HEIGHT");
    if (env_h && *env_h) {
        int v = atoi(env_h);
        if (v >= 200 && v <= 420) osk_height = v;
    }
    const char *env_c = getenv("MUSTANG_OSK_BOTTOM_CHIN");
    if (env_c && *env_c) {
        int v = atoi(env_c);
        if (v >= 0 && v <= 120) bottom_chin = v;
    }
    const char *dbg = getenv("MUSTANG_OSK_TUNE_DEBUG");
    if (dbg && *dbg == '1') debug_log = 1;
    resolve_syms();
}

static const char *obj_type_name(void *obj) {
    if (!obj || !real_g_type_name) return NULL;
    GTypeInstance *inst = (GTypeInstance *)obj;
    if (!inst->g_class) return NULL;
    return real_g_type_name(inst->g_class->g_type);
}

static int has_ancestor_type(void *widget, const char *target_type) {
    if (!real_get_parent) return 0;
    void *cur = widget;
    for (int i = 0; i < 6 && cur; i++) {
        const char *tn = obj_type_name(cur);
        if (tn && strcmp(tn, target_type) == 0) return 1;
        cur = real_get_parent(cur);
    }
    return 0;
}

static void tune_widget(void *widget) {
    const char *tn = obj_type_name(widget);
    if (!tn) return;

    if (strcmp(tn, "PosOskWidget") == 0) {
        if (real_set_size_request) real_set_size_request(widget, -1, osk_height);
        if (real_set_vexpand) real_set_vexpand(widget, 1);
        if (real_set_valign) real_set_valign(widget, 0 /* GTK_ALIGN_FILL */);
    } else if (strcmp(tn, "HdyDeck") == 0) {
        if (real_set_vexpand) real_set_vexpand(widget, 1);
        if (real_set_valign) real_set_valign(widget, 0);
        if (real_set_margin_bottom && bottom_chin > 0) real_set_margin_bottom(widget, bottom_chin);
    } else if (strcmp(tn, "PosCompletionBar") == 0) {
        if (real_get_children && real_set_homogeneous) {
            GList *kids = real_get_children(widget);
            for (GList *l = kids; l; l = l->next) {
                const char *ctn = obj_type_name(l->data);
                if (ctn && strcmp(ctn, "GtkBox") == 0) {
                    real_set_homogeneous(l->data, 0);
                }
            }
            if (real_list_free) real_list_free(kids);
        }
    } else if (strcmp(tn, "GtkButton") == 0 && has_ancestor_type(widget, "PosCompletionBar")) {
        if (real_get_children && real_label_set_ellipsize) {
            GList *kids = real_get_children(widget);
            for (GList *l = kids; l; l = l->next) {
                const char *ctn = obj_type_name(l->data);
                if (ctn && strcmp(ctn, "GtkLabel") == 0) {
                    real_label_set_ellipsize(l->data, 0);
                }
            }
            if (real_list_free) real_list_free(kids);
        }
    } else if (strcmp(tn, "GtkLabel") == 0 && has_ancestor_type(widget, "PosCompletionBar")) {
        if (real_label_set_ellipsize) real_label_set_ellipsize(widget, 0);
    }
}

void g_object_set_property(void *obj, const char *name, const GValue *value) {
    resolve_syms();
    if (obj && name && value) {
        const char *tn = obj_type_name(obj);
        if (tn && strcmp(tn, "HdyDeck") == 0 && strcmp(name, "valign") == 0 &&
            real_value_get_enum && real_value_set_enum && real_value_get_enum(value) == 2) {
            GValue copy = *value;
            real_value_set_enum(&copy, 0 /* GTK_ALIGN_FILL */);
            real_set_property(obj, name, &copy);
            if (real_set_vexpand) real_set_vexpand(obj, 1);
            if (real_set_margin_bottom && bottom_chin > 0) real_set_margin_bottom(obj, bottom_chin);
            if (debug_log)
                fprintf(stderr, "[mustang-osk-tune] HdyDeck valign=FILL margin_bottom=%d\n", bottom_chin);
            return;
        }
        if (strcmp(name, "homogeneous") == 0 && tn && strcmp(tn, "GtkBox") == 0 &&
            real_value_get_boolean && real_value_set_boolean && real_value_get_boolean(value)) {
            if (has_ancestor_type(obj, "PosCompletionBar")) {
                GValue copy = *value;
                real_value_set_boolean(&copy, 0);
                real_set_property(obj, name, &copy);
                if (debug_log)
                    fprintf(stderr, "[mustang-osk-tune] PosCompletionBar GtkBox homogeneous=0\n");
                return;
            }
        }
        if (strcmp(name, "ellipsize") == 0 && tn && strcmp(tn, "GtkLabel") == 0 &&
            real_value_get_enum && real_value_set_enum && real_value_get_enum(value) != 0) {
            if (has_ancestor_type(obj, "PosCompletionBar")) {
                GValue copy = *value;
                real_value_set_enum(&copy, 0);
                real_set_property(obj, name, &copy);
                if (debug_log)
                    fprintf(stderr, "[mustang-osk-tune] PosCompletionBar GtkLabel ellipsize=NONE\n");
                return;
            }
        }
    }
    real_set_property(obj, name, value);
}

void g_object_set(void *obj, const char *first_prop, ...) {
    resolve_syms();
    if (obj && first_prop && strcmp(first_prop, "ellipsize") == 0) {
        const char *tn = obj_type_name(obj);
        if (tn && strcmp(tn, "GtkLabel") == 0 && has_ancestor_type(obj, "PosCompletionBar")) {
            if (real_label_set_ellipsize) {
                real_label_set_ellipsize(obj, 0);
                if (debug_log)
                    fprintf(stderr, "[mustang-osk-tune] g_object_set GtkLabel ellipsize=NONE\n");
                return;
            }
        }
    }
    va_list ap;
    va_start(ap, first_prop);
    real_g_object_set_valist(obj, first_prop, ap);
    va_end(ap);
}

void gtk_widget_show(void *widget) {
    resolve_syms();
    tune_widget(widget);
    real_show(widget);
}

void gtk_widget_show_all(void *widget) {
    resolve_syms();
    tune_widget(widget);
    real_show_all(widget);
}

void gtk_label_set_ellipsize(void *label, int mode) {
    resolve_syms();
    if (mode != 0 && has_ancestor_type(label, "PosCompletionBar")) {
        mode = 0;
    }
    real_label_set_ellipsize(label, mode);
}
