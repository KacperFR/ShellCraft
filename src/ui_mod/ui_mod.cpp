/* ui_mod.cpp -- In-process SceShellUI module for ShellCraft (FW 14.00-14.42).
 * Provides zero-Rest-Mode live font swapping (libScePsm + open hooks + relayout)
 * and live accent color overrides (StyleManager tokens + FocusRenderManager ColorTableTexture). */

#include <onion/detour.h>
#include <ps5/kernel.h>

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define SC_DATA_DIR    "/data/shellcraft"
#define SC_FONT_DIR    "/data/shellcraft/fonts"
#define SC_CFG_PATH    "/data/shellcraft/config.cfg"
#define SC_UI_PID_PATH "/data/shellcraft/ui_mod.pid"
#define SC_UI_QUIT     "/data/shellcraft/ui_quit"
#define SC_UI_LOG      "/data/shellcraft/ui_mod.log"

/* Symbols expected by libonion_detour */
int (*sceKernelMprotect)(void *addr, size_t len, int prot) = nullptr;
bool has_hv_bypass = false;

static FILE *g_log_fp = nullptr;

extern "C" void sc_ui_log(const char *lvl, const char *fmt, ...) {
    char msg[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    if (!g_log_fp)
        g_log_fp = fopen(SC_UI_LOG, "w");
    if (g_log_fp) {
        fprintf(g_log_fp, "%-4s %s\n", lvl ? lvl : "INFO", msg);
        fflush(g_log_fp);
    }
}

/* ---------------- Mono C API (resolved from libmonosgen-2.0.sprx) ---------------- */
struct MonoDomain;
struct MonoAssembly;
struct MonoImage;
struct MonoClass;
struct MonoMethod;
struct MonoClassField;
struct MonoVTable;
struct MonoObject;
struct MonoString;
struct MonoArray;

static MonoDomain   *(*p_mono_get_root_domain)(void) = nullptr;
static void         *(*p_mono_thread_attach)(MonoDomain *) = nullptr;
static void          (*p_mono_assembly_foreach)(void (*)(MonoAssembly *, void *), void *) = nullptr;
static MonoImage    *(*p_mono_assembly_get_image)(MonoAssembly *) = nullptr;
static const char   *(*p_mono_image_get_name)(MonoImage *) = nullptr;
static MonoClass    *(*p_mono_class_from_name)(MonoImage *, const char *, const char *) = nullptr;
static MonoClass    *(*p_mono_class_get_parent)(MonoClass *) = nullptr;
static MonoMethod   *(*p_mono_class_get_method_from_name)(MonoClass *, const char *, int) = nullptr;
static MonoClassField *(*p_mono_class_get_field_from_name)(MonoClass *, const char *) = nullptr;
static MonoVTable   *(*p_mono_class_vtable)(MonoDomain *, MonoClass *) = nullptr;
static MonoClass    *(*p_mono_object_get_class)(MonoObject *) = nullptr;
static void         *(*p_mono_compile_method)(MonoMethod *) = nullptr;
static MonoObject   *(*p_mono_runtime_invoke)(MonoMethod *, void *, void **, MonoObject **) = nullptr;
static MonoString   *(*p_mono_string_new)(MonoDomain *, const char *) = nullptr;
static char         *(*p_mono_string_to_utf8)(MonoString *) = nullptr;
static void          (*p_mono_free)(void *) = nullptr;
static void         *(*p_mono_object_unbox)(MonoObject *) = nullptr;
static void          (*p_mono_field_get_value)(MonoObject *, MonoClassField *, void *) = nullptr;
static void          (*p_mono_field_set_value)(MonoObject *, MonoClassField *, void *) = nullptr;
static void          (*p_mono_field_static_get_value)(MonoVTable *, MonoClassField *, void *) = nullptr;
static uint32_t      (*p_mono_gchandle_new)(MonoObject *, int) = nullptr;
static void          (*p_mono_gchandle_free)(uint32_t) = nullptr;
static int32_t       (*p_mono_array_element_size)(MonoClass *) = nullptr;
static char         *(*p_mono_array_addr_with_size)(MonoArray *, int, uintptr_t) = nullptr;

static MonoImage *g_pui = nullptr;

static int resolve_mono(void) {
    uint32_t h = 0u;
    if (kernel_dynlib_handle(-1, "libmonosgen-2.0.sprx", &h) != 0 || !h)
        return -1;
#define R_MONO(sym) do { \
    p_##sym = (decltype(p_##sym))kernel_dynlib_dlsym(-1, h, #sym); \
    if (!p_##sym) { sc_ui_log("ERR", "mono symbol missing: %s", #sym); return -1; } \
} while (0)
    R_MONO(mono_get_root_domain);
    R_MONO(mono_thread_attach);
    R_MONO(mono_assembly_foreach);
    R_MONO(mono_assembly_get_image);
    R_MONO(mono_image_get_name);
    R_MONO(mono_class_from_name);
    R_MONO(mono_class_get_parent);
    R_MONO(mono_class_get_method_from_name);
    R_MONO(mono_class_get_field_from_name);
    R_MONO(mono_class_vtable);
    R_MONO(mono_object_get_class);
    R_MONO(mono_compile_method);
    R_MONO(mono_runtime_invoke);
    R_MONO(mono_string_new);
    R_MONO(mono_string_to_utf8);
    R_MONO(mono_free);
    R_MONO(mono_object_unbox);
    R_MONO(mono_field_get_value);
    R_MONO(mono_field_set_value);
    R_MONO(mono_field_static_get_value);
    R_MONO(mono_gchandle_new);
    R_MONO(mono_gchandle_free);
    R_MONO(mono_array_addr_with_size);
#undef R_MONO
    p_mono_array_element_size = (decltype(p_mono_array_element_size))kernel_dynlib_dlsym(-1, h, "mono_array_element_size");
    return 0;
}

static void on_assembly(MonoAssembly *a, void *) {
    if (g_pui || !a) return;
    MonoImage *img = p_mono_assembly_get_image(a);
    const char *name = img ? p_mono_image_get_name(img) : nullptr;
    if (name && strcmp(name, "Sce.PlayStation.PUI") == 0)
        g_pui = img;
}

static MonoMethod *find_method(MonoClass *k, const char *name, int params) {
    while (k) {
        MonoMethod *m = p_mono_class_get_method_from_name(k, name, params);
        if (m) return m;
        k = p_mono_class_get_parent(k);
    }
    return nullptr;
}

static MonoObject *call_method(MonoObject *self, const char *name, int params, void **args, bool *ok = nullptr) {
    if (ok) *ok = false;
    if (!self) return nullptr;
    MonoClass *k = p_mono_object_get_class(self);
    MonoMethod *m = k ? find_method(k, name, params) : nullptr;
    if (!m) return nullptr;
    MonoObject *exc = nullptr;
    MonoObject *r = p_mono_runtime_invoke(m, self, args, &exc);
    if (exc) return nullptr;
    if (ok) *ok = true;
    return r;
}

static MonoObject *field_object(MonoObject *obj, const char *name) {
    MonoClass *k = obj ? p_mono_object_get_class(obj) : nullptr;
    while (k) {
        MonoClassField *f = p_mono_class_get_field_from_name(k, name);
        if (f) {
            MonoObject *v = nullptr;
            p_mono_field_get_value(obj, f, &v);
            return v;
        }
        k = p_mono_class_get_parent(k);
    }
    return nullptr;
}

static int field_int(MonoObject *obj, const char *name) {
    MonoClass *k = obj ? p_mono_object_get_class(obj) : nullptr;
    while (k) {
        MonoClassField *f = p_mono_class_get_field_from_name(k, name);
        if (f) {
            int v = 0;
            p_mono_field_get_value(obj, f, &v);
            return v;
        }
        k = p_mono_class_get_parent(k);
    }
    return 0;
}

/* ---------------- Runtime Config State ---------------- */
static struct {
    int      font_enabled;
    char     font_path[256];
    int      accent_enabled;
    float    accent_rgba[4];
    uint32_t accent_glow;
    uint32_t last_gen;
    int      loaded_once;
} g_cfg;

static pthread_mutex_t g_cfg_lock = PTHREAD_MUTEX_INITIALIZER;
static volatile int g_quit = 0;
static DetourHandle g_hooks[8];
static int g_hook_count = 0;

static int hex_nib(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

static bool parse_hex6(const char *s, float rgb[3]) {
    if (!s) return false;
    if (s[0] == '#') s++;
    if (strlen(s) < 6) return false;
    for (int i = 0; i < 3; i++) {
        int hi = hex_nib(s[i * 2]), lo = hex_nib(s[i * 2 + 1]);
        if (hi < 0 || lo < 0) return false;
        rgb[i] = (float)((hi << 4) | lo) / 255.0f;
    }
    return true;
}

static bool load_cfg_if_changed(bool *out_font_changed, bool *out_accent_changed) {
    FILE *f = fopen(SC_CFG_PATH, "r");
    if (!f)
        return false;

    int new_fe = 0, new_ae = 0;
    char new_fname[128] = "";
    char new_hex[16] = "#00D4FF";
    uint32_t new_glow = 75u;
    uint32_t new_gen = 0u;
    char line[256];

    while (fgets(line, sizeof(line), f)) {
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        char *val = eq + 1;
        size_t vl = strlen(val);
        while (vl > 0 && (val[vl - 1] == '\n' || val[vl - 1] == '\r'))
            val[--vl] = '\0';
        if (strcmp(line, "font_enabled") == 0) new_fe = atoi(val) ? 1 : 0;
        else if (strcmp(line, "font_name") == 0) snprintf(new_fname, sizeof(new_fname), "%s", val);
        else if (strcmp(line, "accent_enabled") == 0) new_ae = atoi(val) ? 1 : 0;
        else if (strcmp(line, "accent_hex") == 0) snprintf(new_hex, sizeof(new_hex), "%s", val);
        else if (strcmp(line, "accent_glow") == 0) {
            unsigned long g = strtoul(val, nullptr, 10);
            new_glow = (g <= 100ul) ? (uint32_t)g : 100u;
        } else if (strcmp(line, "gen") == 0) {
            new_gen = (uint32_t)strtoul(val, nullptr, 10);
        }
    }
    fclose(f);

    if (g_cfg.loaded_once && new_gen == g_cfg.last_gen)
        return false;

    char new_fpath[256] = "";
    if (new_fe && new_fname[0])
        snprintf(new_fpath, sizeof(new_fpath), "%s/%s", SC_FONT_DIR, new_fname);

    float rgb[3] = { 0.0f, 0.83f, 1.0f };
    parse_hex6(new_hex, rgb);

    pthread_mutex_lock(&g_cfg_lock);
    bool first = !g_cfg.loaded_once;
    g_cfg.loaded_once = 1;
    g_cfg.last_gen = new_gen;
    *out_font_changed = (first && new_fe) || (g_cfg.font_enabled != new_fe) || (strcmp(g_cfg.font_path, new_fpath) != 0);
    *out_accent_changed = (first && new_ae) || (g_cfg.accent_enabled != new_ae) ||
                          (g_cfg.accent_rgba[0] != rgb[0]) ||
                          (g_cfg.accent_rgba[1] != rgb[1]) ||
                          (g_cfg.accent_rgba[2] != rgb[2]) ||
                          (g_cfg.accent_glow != new_glow);
    g_cfg.font_enabled = new_fe;
    snprintf(g_cfg.font_path, sizeof(g_cfg.font_path), "%s", new_fpath);
    g_cfg.accent_enabled = new_ae;
    g_cfg.accent_rgba[0] = rgb[0];
    g_cfg.accent_rgba[1] = rgb[1];
    g_cfg.accent_rgba[2] = rgb[2];
    g_cfg.accent_rgba[3] = 1.0f;
    g_cfg.accent_glow = new_glow;
    pthread_mutex_unlock(&g_cfg_lock);
    return true;
}

/* ---------------- Live Font Hooks (libScePsm cache-bust + open hook + relayout) ---------------- */
static int (*g_open_orig)(const char *, int, int) = nullptr;
static int (*g_sce_open_orig)(const char *, int, int) = nullptr;

struct PsmFontName {
    uint64_t *record;
    char      stock[32];
    char      copy[2][32];
};
static PsmFontName g_psm_names[16];
static int g_psm_name_count = 0;
static int g_psm_gen = 0;

static bool is_renamed_sst(const char *path) {
    const char *name = path ? strrchr(path, '/') : nullptr;
    if (!name || strncmp(name + 1, "SST-", 4) != 0)
        return false;
    size_t n = strlen(name);
    return n > 9 && name[n - 4] == '.' && name[n - 3] == 'k' &&
           isalnum((unsigned char)name[n - 2]) && isalnum((unsigned char)name[n - 1]);
}

static int open_redirect(int (*orig)(const char *, int, int), const char *path, int flags, int mode) {
    if (!g_quit && is_renamed_sst(path)) {
        char custom[256] = "";
        int en = 0;
        pthread_mutex_lock(&g_cfg_lock);
        en = g_cfg.font_enabled;
        snprintf(custom, sizeof(custom), "%s", g_cfg.font_path);
        pthread_mutex_unlock(&g_cfg_lock);

        int fd = (en && custom[0]) ? orig(custom, flags, mode) : -1;
        if (fd < 0) {
            char stock[512];
            size_t len = strlen(path);
            if (len < sizeof(stock) && len >= 4) {
                memcpy(stock, path, len + 1);
                stock[len - 3] = 'o';
                stock[len - 2] = 't';
                stock[len - 1] = 'f';
                fd = orig(stock, flags, mode);
            }
        }
        return fd;
    }
    return orig(path, flags, mode);
}

static int open_hook(const char *path, int flags, int mode) {
    return open_redirect(g_open_orig, path, flags, mode);
}

static int sce_open_hook(const char *path, int flags, int mode) {
    return open_redirect(g_sce_open_orig, path, flags, mode);
}

struct ScModSeg {
    uint64_t address;
    uint32_t size;
    int32_t  prot;
};
struct ScModInfo {
    uint64_t size;
    char name[256];
    ScModSeg segments[4];
    uint32_t segment_count;
    uint8_t  fingerprint[20];
};

static int (*g_query_prot)(void *, void **, void **, uint32_t *) = nullptr;

static bool ptr_readable(uint64_t addr, uint64_t len) {
    if (!g_query_prot || addr < 0x10000ull)
        return false;
    void *s = nullptr, *e = nullptr;
    uint32_t prot = 0;
    if (g_query_prot((void *)addr, &s, &e, &prot) != 0)
        return false;
    return (prot & 1u) != 0 && (uintptr_t)e >= (uintptr_t)(addr + len);
}

static void find_psm_font_names(void) {
    uint32_t psm = 0;
    ScModInfo info;
    int (*get_info)(int, ScModInfo *) =
        (int (*)(int, ScModInfo *))kernel_dynlib_dlsym(-1, 0x2001, "sceKernelGetModuleInfo");
    g_query_prot =
        (int (*)(void *, void **, void **, uint32_t *))kernel_dynlib_dlsym(-1, 0x2001, "sceKernelQueryMemoryProtection");

    if (kernel_dynlib_handle(getpid(), "libScePsm.sprx", &psm) != 0 || !psm || !get_info) {
        sc_ui_log("WARN", "fonts: libScePsm.sprx not found");
        return;
    }
    memset(&info, 0, sizeof(info));
    info.size = sizeof(info);
    if (get_info((int)psm, &info) != 0)
        return;

    for (uint32_t i = 0; i < info.segment_count && i < 4; i++) {
        const ScModSeg &seg = info.segments[i];
        if ((seg.prot & 4) || (seg.prot & 3) != 3)
            continue;
        uint64_t *p = (uint64_t *)seg.address;
        uint64_t *end = (uint64_t *)(seg.address + seg.size) - 3;
        for (; p <= end && g_psm_name_count < 16; p++) {
            uint64_t len = p[1];
            if (!p[0] || p[2] != 0 || len < 9 || len >= 32)
                continue;
            if (!ptr_readable(p[0], len + 1))
                continue;
            const char *name = (const char *)p[0];
            if (strncmp(name, "SST-", 4) == 0 && name[len] == '\0' &&
                ((len >= 4 && strcmp(name + len - 4, ".otf") == 0) ||
                 (len >= 4 && name[len - 4] == '.' && name[len - 3] == 'k'))) {
                PsmFontName &slot = g_psm_names[g_psm_name_count++];
                slot.record = p;
                snprintf(slot.stock, sizeof(slot.stock), "%s", name);
                if (len >= 4) {
                    slot.stock[len - 3] = 'o';
                    slot.stock[len - 2] = 't';
                    slot.stock[len - 1] = 'f';
                }
            }
        }
    }
    sc_ui_log("OK", "fonts: found %d SST entries in libScePsm", g_psm_name_count);
}

static void bump_psm_font_names(bool restore_stock) {
    g_psm_gen++;
    int buf_idx = g_psm_gen & 1;
    char tag[4];
    snprintf(tag, sizeof(tag), "k%02d", (g_psm_gen % 99) + 1);
    for (int i = 0; i < g_psm_name_count; i++) {
        PsmFontName &slot = g_psm_names[i];
        snprintf(slot.copy[buf_idx], sizeof(slot.copy[buf_idx]), "%s", slot.stock);
        size_t len = strlen(slot.copy[buf_idx]);
        if (!restore_stock && len >= 4) {
            slot.copy[buf_idx][len - 3] = tag[0];
            slot.copy[buf_idx][len - 2] = tag[1];
            slot.copy[buf_idx][len - 1] = tag[2];
        }
        slot.record[0] = (uint64_t)(uintptr_t)slot.copy[buf_idx];
    }
}

static void relayout_text_ui(void) {
    MonoDomain *dom = p_mono_get_root_domain();
    MonoObject *exc = nullptr;
    if (!g_pui || !dom) return;

    MonoClass *ui3 = p_mono_class_from_name(g_pui, "Sce.PlayStation.PUI.UI3", "UIFont");
    MonoMethod *clear = ui3 ? find_method(ui3, "ClearCache", 0) : nullptr;
    if (clear)
        p_mono_runtime_invoke(clear, nullptr, nullptr, &exc);

    MonoClass *mgr = p_mono_class_from_name(g_pui, "Sce.PlayStation.PUI", "UIFontManager");
    MonoClassField *lru = mgr ? p_mono_class_get_field_from_name(mgr, "lruCache") : nullptr;
    MonoVTable *vt = lru ? p_mono_class_vtable(dom, mgr) : nullptr;
    MonoObject *cache = nullptr;
    if (vt)
        p_mono_field_static_get_value(vt, lru, &cache);
    MonoClassField *cnt_f = cache ? p_mono_class_get_field_from_name(p_mono_object_get_class(cache), "_count") : nullptr;
    if (cnt_f) {
        int zero = 0;
        p_mono_field_set_value(cache, cnt_f, &zero);
    }

    MonoClass *uisys = p_mono_class_from_name(g_pui, "Sce.PlayStation.PUI", "UISystem");
    MonoMethod *get_ls = uisys ? find_method(uisys, "get_LayoutSettings", 0) : nullptr;
    exc = nullptr;
    MonoObject *ls = get_ls ? p_mono_runtime_invoke(get_ls, nullptr, nullptr, &exc) : nullptr;
    if (ls && !exc) {
        MonoClass *lsk = p_mono_object_get_class(ls);
        MonoMethod *get_loc = find_method(lsk, "get_ForceOverriddenLocale", 0);
        MonoMethod *set_loc = find_method(lsk, "set_ForceOverriddenLocale", 1);
        if (get_loc && set_loc) {
            exc = nullptr;
            MonoString *cur = (MonoString *)p_mono_runtime_invoke(get_loc, ls, nullptr, &exc);
            const char *u = (cur && !exc) ? p_mono_string_to_utf8(cur) : nullptr;
            bool empty = (!u || u[0] == '\0');
            if (u) p_mono_free((void *)u);
            if (!exc && empty) {
                void *args[1] = { cur ? nullptr : p_mono_string_new(dom, "") };
                p_mono_runtime_invoke(set_loc, ls, args, &exc);
            }
        }
    }
    sc_ui_log("OK", "fonts: relayout applied (psm_gen=%d)", g_psm_gen);
}

/* ---------------- Live Accent Color Overrides (StyleManager + FocusRenderManager) ---------------- */
static constexpr size_t kUiColorBytes = 20;
static constexpr size_t kTableMax = 64;

struct SavedToken {
    const char *key;
    uint8_t     stock[kUiColorBytes];
    bool        saved;
};

static SavedToken g_tokens[] = {
    { "focus.stroke.enabled", {}, false },
    { "focus.fill.enabled", {}, false },
    { "progress-indicator.accent.running.enabled", {}, false },
    { "button.fill.focused", {}, false },
    { "switch.track.selected.enabled", {}, false },
    { "switch.thumb.selected.enabled", {}, false },
    { "list.label.primary.enabled", {}, false },
};

static uint8_t  g_table_stock[kTableMax][kUiColorBytes];
static int      g_table_size = -1;
static uint32_t g_tex_handle = 0u;
static MonoObject *g_stock_tex = nullptr;
static uint32_t g_stock_tex_handle = 0u;

static void apply_accent_ui(bool enabled, const float rgba[4], uint32_t glow_pct) {
    MonoDomain *dom = p_mono_get_root_domain();
    if (!g_pui || !dom) return;

    MonoClass *uisys = p_mono_class_from_name(g_pui, "Sce.PlayStation.PUI", "UISystem");
    MonoMethod *get_sm = uisys ? find_method(uisys, "get_StyleManager", 0) : nullptr;
    MonoObject *exc = nullptr;
    MonoObject *sm = get_sm ? p_mono_runtime_invoke(get_sm, nullptr, nullptr, &exc) : nullptr;
    if (!sm || exc) return;

    int none = 0;
    void *tok_args[1] = { &none };
    MonoObject *dict = call_method(sm, "ActiveColorToken", 1, tok_args);
    if (dict) {
        for (size_t i = 0; i < sizeof(g_tokens) / sizeof(g_tokens[0]); i++) {
            MonoString *k = p_mono_string_new(dom, g_tokens[i].key);
            void *ga[1] = { k };
            MonoObject *boxed = call_method(dict, "get_Item", 1, ga);
            if (!g_tokens[i].saved && boxed) {
                memcpy(g_tokens[i].stock, p_mono_object_unbox(boxed), kUiColorBytes);
                g_tokens[i].saved = true;
            }
            if (!g_tokens[i].saved) continue;

            uint8_t val[32] = {};
            memcpy(val, g_tokens[i].stock, kUiColorBytes);
            if (enabled) {
                float c[4] = { rgba[0], rgba[1], rgba[2], 1.0f };
                if (strcmp(g_tokens[i].key, "focus.fill.enabled") == 0)
                    c[3] = (float)glow_pct / 100.0f;
                else if (strcmp(g_tokens[i].key, "switch.track.selected.enabled") == 0)
                    c[3] = 0.55f;
                memcpy(val, c, sizeof(c));
            }
            void *sa[2] = { k, val };
            call_method(dict, "set_Item", 2, sa);
        }
        uint8_t col_upd = 1, shp_upd = 0;
        void *ua[2] = { &col_upd, &shp_upd };
        call_method(sm, "StyleManagerUpdated", 2, ua);
    }

    /* Update live FocusRenderManager ColorTableTexture + ThemeColor */
    MonoClass *fm = p_mono_class_from_name(g_pui, "Sce.PlayStation.PUI", "FocusManager");
    MonoMethod *get_ren = fm ? find_method(fm, "get_Renderer", 0) : nullptr;
    exc = nullptr;
    MonoObject *renderer = get_ren ? p_mono_runtime_invoke(get_ren, nullptr, nullptr, &exc) : nullptr;
    MonoObject *list = (renderer && !exc) ? field_object(renderer, "focusRenderManagers") : nullptr;
    MonoArray *items = list ? (MonoArray *)field_object(list, "_items") : nullptr;
    int count = list ? field_int(list, "_size") : 0;

    MonoClass *frm = p_mono_class_from_name(g_pui, "Sce.PlayStation.PUI.UI3", "FocusRenderManager");
    MonoClassField *dct_f = frm ? p_mono_class_get_field_from_name(frm, "DefaultColorTable") : nullptr;
    MonoVTable *frm_vt = dct_f ? p_mono_class_vtable(dom, frm) : nullptr;
    MonoObject *table_list = nullptr;
    if (frm_vt)
        p_mono_field_static_get_value(frm_vt, dct_f, &table_list);
    MonoArray *titems = table_list ? (MonoArray *)field_object(table_list, "_items") : nullptr;
    int tsize = table_list ? field_int(table_list, "_size") : 0;

    MonoObject *new_tex = nullptr;
    if (titems && tsize > 0 && tsize <= (int)kTableMax) {
        if (g_table_size < 0) {
            g_table_size = tsize;
            for (int i = 0; i < tsize; i++) {
                memcpy(g_table_stock[i],
                       p_mono_array_addr_with_size(titems, (int)kUiColorBytes, (uintptr_t)i),
                       kUiColorBytes);
            }
        }
        if (enabled) {
            float gain = 1.0f + ((float)glow_pct / 100.0f) * 0.4f;
            for (int i = 0; i < g_table_size; i++) {
                uint8_t *entry = (uint8_t *)p_mono_array_addr_with_size(titems, (int)kUiColorBytes, (uintptr_t)i);
                float c[4];
                memcpy(c, g_table_stock[i], sizeof(c));
                c[0] = rgba[0] * gain;
                c[1] = rgba[1] * gain;
                c[2] = rgba[2] * gain;
                memcpy(entry, c, sizeof(c));
            }
            MonoMethod *gen = find_method(frm, "GenerateColorTableTexture", 1);
            void *ga[1] = { table_list };
            exc = nullptr;
            new_tex = gen ? p_mono_runtime_invoke(gen, nullptr, ga, &exc) : nullptr;
            /* Restore static DefaultColorTable immediately */
            for (int i = 0; i < g_table_size; i++) {
                memcpy(p_mono_array_addr_with_size(titems, (int)kUiColorBytes, (uintptr_t)i),
                       g_table_stock[i], kUiColorBytes);
            }
            if (new_tex && !exc) {
                if (g_tex_handle) p_mono_gchandle_free(g_tex_handle);
                g_tex_handle = p_mono_gchandle_new(new_tex, 1);
            } else {
                new_tex = nullptr;
            }
        }
    }

    int applied_widgets = 0;
    for (int i = 0; items && i < count; i++) {
        MonoObject *m = *(MonoObject **)p_mono_array_addr_with_size(items, (int)sizeof(void *), (uintptr_t)i);
        if (!m) continue;
        MonoObject *cur = field_object(m, "currentFocusWidget");
        MonoObject *wlist[64];
        int wn = 0;
        if (cur) wlist[wn++] = cur;
        MonoObject *wdict = field_object(m, "renderWidgetListByScene");
        MonoArray *entries = wdict ? (MonoArray *)field_object(wdict, "entries") : nullptr;
        int wsize = wdict ? field_int(wdict, "size") : 0;
        for (int j = 0; entries && j < wsize && wn < 64; j++) {
            char *ent = p_mono_array_addr_with_size(entries, 16, (uintptr_t)j);
            MonoObject *w = nullptr;
            if (ent) memcpy(&w, ent + 8, sizeof(w));
            if (w) wlist[wn++] = w;
        }
        for (int wi = 0; wi < wn; wi++) {
            static const char *const kFields[2] = { "lineFocusElement", "areaFocusElement" };
            for (int fi = 0; fi < 2; fi++) {
                MonoObject *el = field_object(wlist[wi], kFields[fi]);
                if (!el) continue;
                if (!g_stock_tex) {
                    MonoObject *stex = call_method(el, "get_ColorTableTexture", 0, nullptr);
                    if (stex) {
                        g_stock_tex = stex;
                        g_stock_tex_handle = p_mono_gchandle_new(stex, 1);
                    }
                }
                MonoObject *tex = enabled ? new_tex : g_stock_tex;
                if (tex) {
                    void *ta[1] = { tex };
                    call_method(el, "set_ColorTableTexture", 1, ta);
                }
                applied_widgets++;
            }
        }
    }
    sc_ui_log("OK", "accent: enabled=%d widgets=%d", enabled ? 1 : 0, applied_widgets);
}

/* ---------------- Mono UI Thread Tick Hook ---------------- */
static void (*g_app_update_orig)(MonoObject *) = nullptr;
static int g_frame_div = 0;

static void app_update_hook(MonoObject *self) {
    if (g_app_update_orig)
        g_app_update_orig(self);

    if (g_quit)
        return;

    if ((++g_frame_div % 15) != 0)
        return;

    struct stat qst;
    if (stat(SC_UI_QUIT, &qst) == 0) {
        unlink(SC_UI_QUIT);
        g_quit = 1;
        return;
    }

    bool f_chg = false, a_chg = false;
    if (load_cfg_if_changed(&f_chg, &a_chg)) {
        if (f_chg) {
            bump_psm_font_names(!g_cfg.font_enabled);
            relayout_text_ui();
        }
        if (a_chg) {
            apply_accent_ui(g_cfg.accent_enabled != 0, g_cfg.accent_rgba, g_cfg.accent_glow);
        }
    }
}

static bool add_hook(uint64_t addr, void *dst, void **orig, const char *name) {
    DetourHandle h{};
    if (!addr) return false;
    if (!InstallDetourEx(addr, dst, orig, &h)) {
        sc_ui_log("ERR", "hook %s failed: %s", name, DetourLastError());
        return false;
    }
    if (g_hook_count < 8)
        g_hooks[g_hook_count++] = h;
    sc_ui_log("OK", "hooked %s at 0x%lx", name, (unsigned long)addr);
    return true;
}

int main(void) {
    {
        FILE *pf = fopen(SC_UI_PID_PATH, "w");
        if (pf) {
            fprintf(pf, "%d\n", (int)getpid());
            fclose(pf);
        }
    }
    sc_ui_log("INFO", "ShellCraft UI module starting in SceShellUI pid=%d", (int)getpid());

    /* Resolve sceKernelMprotect for libonion_detour */
    sceKernelMprotect = (int (*)(void *, size_t, int))kernel_dynlib_dlsym(-1, 0x2001, "sceKernelMprotect");

    {
        char probe[16];
        has_hv_bypass = (mprotect(probe, sizeof(probe), PROT_READ | PROT_WRITE | PROT_EXEC) == 0);
    }

    if (resolve_mono() != 0) {
        sc_ui_log("ERR", "resolve_mono failed");
        return 1;
    }

    MonoDomain *dom = p_mono_get_root_domain();
    if (!dom) {
        sc_ui_log("ERR", "mono_get_root_domain null");
        return 1;
    }
    p_mono_thread_attach(dom);
    p_mono_assembly_foreach(on_assembly, nullptr);
    if (!g_pui) {
        sc_ui_log("ERR", "Sce.PlayStation.PUI image not found");
        return 1;
    }

    find_psm_font_names();

    /* Hook open & sceKernelOpen for live font redirection */
    void *fn_open = (void *)kernel_dynlib_dlsym(-1, 0x2001, "open");
    if (!fn_open) {
        uint32_t libc_h = 0u;
        if (kernel_dynlib_handle(-1, "libSceLibcInternal.sprx", &libc_h) == 0 && libc_h)
            fn_open = (void *)kernel_dynlib_dlsym(-1, libc_h, "open");
    }
    void *fn_sce_open = (void *)kernel_dynlib_dlsym(-1, 0x2001, "sceKernelOpen");
    add_hook((uint64_t)fn_open, (void *)&open_hook, (void **)&g_open_orig, "open");
    add_hook((uint64_t)fn_sce_open, (void *)&sce_open_hook, (void **)&g_sce_open_orig, "sceKernelOpen");

    /* Hook Sce.PlayStation.PUI.Application.Update() on UI thread */
    MonoClass *app = p_mono_class_from_name(g_pui, "Sce.PlayStation.PUI", "Application");
    MonoMethod *upd = app ? find_method(app, "Update", 0) : nullptr;
    void *upd_addr = upd ? p_mono_compile_method(upd) : nullptr;
    if (!add_hook((uint64_t)upd_addr, (void *)&app_update_hook, (void **)&g_app_update_orig, "Application.Update")) {
        sc_ui_log("ERR", "failed hooking Application.Update");
        return 1;
    }

    g_cfg.loaded_once = 0;

    while (!g_quit)
        usleep(100000);

    for (int i = g_hook_count - 1; i >= 0; i--)
        RevertDetour(&g_hooks[i]);
    if (g_tex_handle) p_mono_gchandle_free(g_tex_handle);
    if (g_stock_tex_handle) p_mono_gchandle_free(g_stock_tex_handle);
    unlink(SC_UI_PID_PATH);
    sc_ui_log("INFO", "ShellCraft UI module unloaded cleanly");
    return 0;
}
