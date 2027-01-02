#include "pluto_win_internal.h"
#include <stddef.h>
#include <math.h>

/* ── Minimal C ABI declarations for the 3 C++-only WinRT interop headers ─ */

typedef struct PlutoDQOptions {
    DWORD dwSize;
    int threadType;
    int apartmentType;
} PlutoDQOptions;

HRESULT WINAPI CreateDispatcherQueueController(PlutoDQOptions options, IUnknown** controller);

/* ICompositorDesktopInterop {29E691FA-4567-4DCA-B319-D0F207EB6807} */
static const GUID PLUTO_IID_ICompositorDesktopInterop =
    { 0x29e691fa, 0x4567, 0x4dca, { 0xb3, 0x19, 0xd0, 0xf2, 0x07, 0xeb, 0x68, 0x07 } };

typedef struct IPlutoCompositorDesktopInterop IPlutoCompositorDesktopInterop;
typedef struct IPlutoCompositorDesktopInteropVtbl {
    HRESULT (STDMETHODCALLTYPE* QueryInterface)(IPlutoCompositorDesktopInterop*, REFIID, void**);
    ULONG   (STDMETHODCALLTYPE* AddRef)(IPlutoCompositorDesktopInterop*);
    ULONG   (STDMETHODCALLTYPE* Release)(IPlutoCompositorDesktopInterop*);
    HRESULT (STDMETHODCALLTYPE* CreateDesktopWindowTarget)(
        IPlutoCompositorDesktopInterop*, HWND, BOOL,
        __x_ABI_CWindows_CUI_CComposition_CDesktop_CIDesktopWindowTarget**);
} IPlutoCompositorDesktopInteropVtbl;
struct IPlutoCompositorDesktopInterop { IPlutoCompositorDesktopInteropVtbl* lpVtbl; };

/* IGraphicsEffectD2D1Interop {2FC57384-A068-44D7-A331-30982FCF7177} */
static const GUID PLUTO_IID_IGraphicsEffectD2D1Interop =
    { 0x2fc57384, 0xa068, 0x44d7, { 0xa3, 0x31, 0x30, 0x98, 0x2f, 0xcf, 0x71, 0x77 } };

typedef struct IPlutoGraphicsEffectD2D1Interop IPlutoGraphicsEffectD2D1Interop;
typedef struct IPlutoGraphicsEffectD2D1InteropVtbl {
    HRESULT (STDMETHODCALLTYPE* QueryInterface)(IPlutoGraphicsEffectD2D1Interop*, REFIID, void**);
    ULONG   (STDMETHODCALLTYPE* AddRef)(IPlutoGraphicsEffectD2D1Interop*);
    ULONG   (STDMETHODCALLTYPE* Release)(IPlutoGraphicsEffectD2D1Interop*);
    HRESULT (STDMETHODCALLTYPE* GetEffectId)(IPlutoGraphicsEffectD2D1Interop*, GUID*);
    HRESULT (STDMETHODCALLTYPE* GetNamedPropertyMapping)(IPlutoGraphicsEffectD2D1Interop*, LPCWSTR, UINT*, int*);
    HRESULT (STDMETHODCALLTYPE* GetPropertyCount)(IPlutoGraphicsEffectD2D1Interop*, UINT*);
    HRESULT (STDMETHODCALLTYPE* GetProperty)(IPlutoGraphicsEffectD2D1Interop*, UINT, __x_ABI_CWindows_CFoundation_CIPropertyValue**);
    HRESULT (STDMETHODCALLTYPE* GetSource)(IPlutoGraphicsEffectD2D1Interop*, UINT, __x_ABI_CWindows_CGraphics_CEffects_CIGraphicsEffectSource**);
    HRESULT (STDMETHODCALLTYPE* GetSourceCount)(IPlutoGraphicsEffectD2D1Interop*, UINT*);
} IPlutoGraphicsEffectD2D1InteropVtbl;
struct IPlutoGraphicsEffectD2D1Interop { IPlutoGraphicsEffectD2D1InteropVtbl* lpVtbl; };

static const GUID CLSID_D2D1_GAUSSIAN_BLUR =
    { 0x1feb6d69, 0x2fe6, 0x4ac9, { 0x8c, 0x58, 0x1d, 0x7f, 0x93, 0xe7, 0xa6, 0xa5 } };
static const GUID CLSID_D2D1_SATURATION =
    { 0x5cb2d9cf, 0x327d, 0x459f, { 0xa0, 0xce, 0x40, 0xc0, 0xb2, 0x08, 0x6b, 0xf7 } };

/* ── Custom IGraphicsEffect + IGraphicsEffectSource + IGraphicsEffectD2D1Interop ─ */

typedef struct EffectProp {
    int is_u32;
    float f;
    UINT32 u;
} EffectProp;

typedef struct PlutoEffect {
    __x_ABI_CWindows_CGraphics_CEffects_CIGraphicsEffectVtbl* effect_vtbl;
    IPlutoGraphicsEffectD2D1InteropVtbl* d2d_vtbl;
    LONG refs;
    GUID id;
    EffectProp props[4];
    UINT prop_count;
    __x_ABI_CWindows_CGraphics_CEffects_CIGraphicsEffectSource* source;
} PlutoEffect;

static __x_ABI_CWindows_CFoundation_CIPropertyValueStatics* g_prop_statics = NULL;

static HRESULT pluto_effect_qi_impl(PlutoEffect* e, REFIID riid, void** ppv) {
    if (IsEqualIID(riid, &IID_IUnknown) ||
        IsEqualIID(riid, &IID_IInspectable) ||
        IsEqualIID(riid, &IID___x_ABI_CWindows_CGraphics_CEffects_CIGraphicsEffect) ||
        IsEqualIID(riid, &IID___x_ABI_CWindows_CGraphics_CEffects_CIGraphicsEffectSource)) {
        *ppv = &e->effect_vtbl;
        InterlockedIncrement(&e->refs);
        return S_OK;
    }
    if (IsEqualIID(riid, &PLUTO_IID_IGraphicsEffectD2D1Interop)) {
        *ppv = &e->d2d_vtbl;
        InterlockedIncrement(&e->refs);
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

static ULONG pluto_effect_release_impl(PlutoEffect* e) {
    ULONG r = (ULONG)InterlockedDecrement(&e->refs);
    if (r == 0) {
        if (e->source) e->source->lpVtbl->Release(e->source);
        free(e);
    }
    return r;
}

static HRESULT STDMETHODCALLTYPE eff_qi(__x_ABI_CWindows_CGraphics_CEffects_CIGraphicsEffect* s, REFIID riid, void** ppv) {
    return pluto_effect_qi_impl((PlutoEffect*)s, riid, ppv);
}
static ULONG STDMETHODCALLTYPE eff_addref(__x_ABI_CWindows_CGraphics_CEffects_CIGraphicsEffect* s) {
    return (ULONG)InterlockedIncrement(&((PlutoEffect*)s)->refs);
}
static ULONG STDMETHODCALLTYPE eff_release(__x_ABI_CWindows_CGraphics_CEffects_CIGraphicsEffect* s) {
    return pluto_effect_release_impl((PlutoEffect*)s);
}
static HRESULT STDMETHODCALLTYPE eff_get_iids(__x_ABI_CWindows_CGraphics_CEffects_CIGraphicsEffect* s, ULONG* n, IID** iids) {
    (void)s; *n = 0; *iids = NULL; return S_OK;
}
static HRESULT STDMETHODCALLTYPE eff_get_rt_name(__x_ABI_CWindows_CGraphics_CEffects_CIGraphicsEffect* s, HSTRING* name) {
    (void)s; *name = NULL; return S_OK;
}
static HRESULT STDMETHODCALLTYPE eff_get_trust(__x_ABI_CWindows_CGraphics_CEffects_CIGraphicsEffect* s, TrustLevel* lvl) {
    (void)s; *lvl = BaseTrust; return S_OK;
}
static HRESULT STDMETHODCALLTYPE eff_get_name(__x_ABI_CWindows_CGraphics_CEffects_CIGraphicsEffect* s, HSTRING* name) {
    (void)s; *name = NULL; return S_OK;
}
static HRESULT STDMETHODCALLTYPE eff_put_name(__x_ABI_CWindows_CGraphics_CEffects_CIGraphicsEffect* s, HSTRING name) {
    (void)s; (void)name; return S_OK;
}

static __x_ABI_CWindows_CGraphics_CEffects_CIGraphicsEffectVtbl g_eff_vtbl = {
    eff_qi, eff_addref, eff_release, eff_get_iids, eff_get_rt_name, eff_get_trust, eff_get_name, eff_put_name
};

static PlutoEffect* eff_from_d2d(IPlutoGraphicsEffectD2D1Interop* s) {
    return (PlutoEffect*)((char*)s - offsetof(PlutoEffect, d2d_vtbl));
}
static HRESULT STDMETHODCALLTYPE d2d_qi(IPlutoGraphicsEffectD2D1Interop* s, REFIID riid, void** ppv) {
    return pluto_effect_qi_impl(eff_from_d2d(s), riid, ppv);
}
static ULONG STDMETHODCALLTYPE d2d_addref(IPlutoGraphicsEffectD2D1Interop* s) {
    return (ULONG)InterlockedIncrement(&eff_from_d2d(s)->refs);
}
static ULONG STDMETHODCALLTYPE d2d_release(IPlutoGraphicsEffectD2D1Interop* s) {
    return pluto_effect_release_impl(eff_from_d2d(s));
}
static HRESULT STDMETHODCALLTYPE d2d_get_id(IPlutoGraphicsEffectD2D1Interop* s, GUID* id) {
    *id = eff_from_d2d(s)->id;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE d2d_get_mapping(IPlutoGraphicsEffectD2D1Interop* s, LPCWSTR name, UINT* idx, int* map) {
    (void)s; (void)name;
    if (!idx || !map) return E_INVALIDARG;
    *idx = 0;
    *map = 1; /* GRAPHICS_EFFECT_PROPERTY_MAPPING_DIRECT */
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE d2d_get_prop_count(IPlutoGraphicsEffectD2D1Interop* s, UINT* count) {
    *count = eff_from_d2d(s)->prop_count;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE d2d_get_prop(IPlutoGraphicsEffectD2D1Interop* s, UINT idx, __x_ABI_CWindows_CFoundation_CIPropertyValue** out) {
    PlutoEffect* e = eff_from_d2d(s);
    if (idx >= e->prop_count || !g_prop_statics) return E_BOUNDS;
    IInspectable* val = NULL;
    HRESULT hr = e->props[idx].is_u32
        ? g_prop_statics->lpVtbl->CreateUInt32(g_prop_statics, e->props[idx].u, &val)
        : g_prop_statics->lpVtbl->CreateSingle(g_prop_statics, e->props[idx].f, &val);
    if (FAILED(hr) || !val) return hr;
    hr = val->lpVtbl->QueryInterface(val, &IID___x_ABI_CWindows_CFoundation_CIPropertyValue, (void**)out);
    val->lpVtbl->Release(val);
    return hr;
}
static HRESULT STDMETHODCALLTYPE d2d_get_src(IPlutoGraphicsEffectD2D1Interop* s, UINT idx, __x_ABI_CWindows_CGraphics_CEffects_CIGraphicsEffectSource** out) {
    PlutoEffect* e = eff_from_d2d(s);
    if (idx != 0 || !e->source) return E_BOUNDS;
    e->source->lpVtbl->AddRef(e->source);
    *out = e->source;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE d2d_get_src_count(IPlutoGraphicsEffectD2D1Interop* s, UINT* count) {
    (void)s;
    *count = 1;
    return S_OK;
}

static IPlutoGraphicsEffectD2D1InteropVtbl g_d2d_vtbl = {
    d2d_qi, d2d_addref, d2d_release,
    d2d_get_id, d2d_get_mapping, d2d_get_prop_count, d2d_get_prop, d2d_get_src, d2d_get_src_count
};

static __x_ABI_CWindows_CGraphics_CEffects_CIGraphicsEffect* make_blur_effect(
    float blur, __x_ABI_CWindows_CGraphics_CEffects_CIGraphicsEffectSource* src)
{
    PlutoEffect* e = (PlutoEffect*)calloc(1, sizeof(PlutoEffect));
    e->effect_vtbl = &g_eff_vtbl;
    e->d2d_vtbl = &g_d2d_vtbl;
    e->refs = 1;
    e->id = CLSID_D2D1_GAUSSIAN_BLUR;
    e->prop_count = 3;
    e->props[0].is_u32 = 0; e->props[0].f = blur;
    e->props[1].is_u32 = 1; e->props[1].u = 1; /* balanced */
    e->props[2].is_u32 = 1; e->props[2].u = 1; /* hard border */
    e->source = src;
    if (src) src->lpVtbl->AddRef(src);
    return (__x_ABI_CWindows_CGraphics_CEffects_CIGraphicsEffect*)e;
}

static __x_ABI_CWindows_CGraphics_CEffects_CIGraphicsEffect* make_sat_effect(
    float sat, __x_ABI_CWindows_CGraphics_CEffects_CIGraphicsEffectSource* src)
{
    PlutoEffect* e = (PlutoEffect*)calloc(1, sizeof(PlutoEffect));
    e->effect_vtbl = &g_eff_vtbl;
    e->d2d_vtbl = &g_d2d_vtbl;
    e->refs = 1;
    e->id = CLSID_D2D1_SATURATION;
    e->prop_count = 1;
    e->props[0].is_u32 = 0; e->props[0].f = sat;
    e->source = src;
    if (src) src->lpVtbl->AddRef(src);
    return (__x_ABI_CWindows_CGraphics_CEffects_CIGraphicsEffect*)e;
}

/* ── Composition tree state ──────────────────────────────────────────── */

typedef struct GlassLayer {
    __x_ABI_CWindows_CUI_CComposition_CISpriteVisual* sprite;
    __x_ABI_CWindows_CUI_CComposition_CIVisual* visual;
    __x_ABI_CWindows_CUI_CComposition_CICompositionRoundedRectangleGeometry* geom;
} GlassLayer;

typedef struct IslandSlot {
    char id[64];
    GlassLayer rim;
    GlassLayer body;
} IslandSlot;

static IUnknown* g_dq_controller = NULL;
static __x_ABI_CWindows_CUI_CComposition_CICompositor* g_comp = NULL;
static __x_ABI_CWindows_CUI_CComposition_CICompositor2* g_comp2 = NULL;
static __x_ABI_CWindows_CUI_CComposition_CICompositor5* g_comp5 = NULL;
static __x_ABI_CWindows_CUI_CComposition_CICompositor6* g_comp6 = NULL;
static __x_ABI_CWindows_CUI_CComposition_CDesktop_CIDesktopWindowTarget* g_target = NULL;
static __x_ABI_CWindows_CUI_CComposition_CISpriteVisual* g_bg_sprite = NULL;
static __x_ABI_CWindows_CUI_CComposition_CIVisual* g_bg_vis = NULL;
static __x_ABI_CWindows_CUI_CComposition_CIContainerVisual* g_pages = NULL;
static __x_ABI_CWindows_CUI_CComposition_CIContainerVisual* g_glass = NULL;
static __x_ABI_CWindows_CUI_CComposition_CIContainerVisual* g_ui = NULL;

static IslandSlot g_islands[48];
static uint32_t g_island_count = 0;

static void insert_child(__x_ABI_CWindows_CUI_CComposition_CIContainerVisual* parent, IUnknown* child_unk) {
    if (!parent || !child_unk) return;
    __x_ABI_CWindows_CUI_CComposition_CIVisualCollection* col = NULL;
    __x_ABI_CWindows_CUI_CComposition_CIVisual* vis = NULL;
    if (SUCCEEDED(parent->lpVtbl->get_Children(parent, &col)) && col) {
        if (SUCCEEDED(child_unk->lpVtbl->QueryInterface(child_unk, &IID___x_ABI_CWindows_CUI_CComposition_CIVisual, (void**)&vis)) && vis) {
            col->lpVtbl->InsertAtTop(col, vis);
            vis->lpVtbl->Release(vis);
        }
        col->lpVtbl->Release(col);
    }
}

static bool create_glass_layer(float blur, float sat, GlassLayer* out) {
    ZeroMemory(out, sizeof(*out));
    if (!g_comp || !g_comp2 || !g_comp5 || !g_comp6) return false;

    HSTRING hparam_cls = NULL, hpage = NULL;
    WindowsCreateString(L"Windows.UI.Composition.CompositionEffectSourceParameter", 55, &hparam_cls);
    WindowsCreateString(L"page", 4, &hpage);

    __x_ABI_CWindows_CUI_CComposition_CICompositionEffectSourceParameterFactory* pfac = NULL;
    HRESULT hr = RoGetActivationFactory(hparam_cls, &IID___x_ABI_CWindows_CUI_CComposition_CICompositionEffectSourceParameterFactory, (void**)&pfac);
    WindowsDeleteString(hparam_cls);
    if (FAILED(hr) || !pfac) {
        WindowsDeleteString(hpage);
        return false;
    }
    __x_ABI_CWindows_CUI_CComposition_CICompositionEffectSourceParameter* param = NULL;
    hr = pfac->lpVtbl->Create(pfac, hpage, &param);
    pfac->lpVtbl->Release(pfac);
    if (FAILED(hr) || !param) {
        WindowsDeleteString(hpage);
        return false;
    }
    __x_ABI_CWindows_CGraphics_CEffects_CIGraphicsEffectSource* param_src = NULL;
    param->lpVtbl->QueryInterface(param, &IID___x_ABI_CWindows_CGraphics_CEffects_CIGraphicsEffectSource, (void**)&param_src);
    param->lpVtbl->Release(param);

    __x_ABI_CWindows_CGraphics_CEffects_CIGraphicsEffect* blurred = make_blur_effect(blur, param_src);
    if (param_src) param_src->lpVtbl->Release(param_src);

    __x_ABI_CWindows_CGraphics_CEffects_CIGraphicsEffectSource* blurred_src = NULL;
    blurred->lpVtbl->QueryInterface(blurred, &IID___x_ABI_CWindows_CGraphics_CEffects_CIGraphicsEffectSource, (void**)&blurred_src);
    __x_ABI_CWindows_CGraphics_CEffects_CIGraphicsEffect* vivid = make_sat_effect(sat, blurred_src);
    if (blurred_src) blurred_src->lpVtbl->Release(blurred_src);
    blurred->lpVtbl->Release(blurred);

    __x_ABI_CWindows_CUI_CComposition_CICompositionEffectFactory* efac = NULL;
    hr = g_comp->lpVtbl->CreateEffectFactory(g_comp, vivid, &efac);
    vivid->lpVtbl->Release(vivid);
    if (FAILED(hr) || !efac) {
        WindowsDeleteString(hpage);
        return false;
    }

    __x_ABI_CWindows_CUI_CComposition_CICompositionEffectBrush* ebrush = NULL;
    hr = efac->lpVtbl->CreateBrush(efac, &ebrush);
    efac->lpVtbl->Release(efac);
    if (FAILED(hr) || !ebrush) {
        WindowsDeleteString(hpage);
        return false;
    }

    __x_ABI_CWindows_CUI_CComposition_CICompositionBackdropBrush* bbrush = NULL;
    hr = g_comp2->lpVtbl->CreateBackdropBrush(g_comp2, &bbrush);
    if (SUCCEEDED(hr) && bbrush) {
        __x_ABI_CWindows_CUI_CComposition_CICompositionBrush* base_b = NULL;
        bbrush->lpVtbl->QueryInterface(bbrush, &IID___x_ABI_CWindows_CUI_CComposition_CICompositionBrush, (void**)&base_b);
        if (base_b) {
            ebrush->lpVtbl->SetSourceParameter(ebrush, hpage, base_b);
            base_b->lpVtbl->Release(base_b);
        }
        bbrush->lpVtbl->Release(bbrush);
    }
    WindowsDeleteString(hpage);

    __x_ABI_CWindows_CUI_CComposition_CISpriteVisual* sprite = NULL;
    hr = g_comp->lpVtbl->CreateSpriteVisual(g_comp, &sprite);
    if (FAILED(hr) || !sprite) {
        ebrush->lpVtbl->Release(ebrush);
        return false;
    }
    __x_ABI_CWindows_CUI_CComposition_CICompositionBrush* ebrush_base = NULL;
    ebrush->lpVtbl->QueryInterface(ebrush, &IID___x_ABI_CWindows_CUI_CComposition_CICompositionBrush, (void**)&ebrush_base);
    if (ebrush_base) {
        sprite->lpVtbl->put_Brush(sprite, ebrush_base);
        ebrush_base->lpVtbl->Release(ebrush_base);
    }
    ebrush->lpVtbl->Release(ebrush);

    __x_ABI_CWindows_CUI_CComposition_CICompositionRoundedRectangleGeometry* geom = NULL;
    __x_ABI_CWindows_CUI_CComposition_CIVisual* vis = NULL;
    sprite->lpVtbl->QueryInterface(sprite, &IID___x_ABI_CWindows_CUI_CComposition_CIVisual, (void**)&vis);
    if (SUCCEEDED(g_comp5->lpVtbl->CreateRoundedRectangleGeometry(g_comp5, &geom)) && geom && vis) {
        __x_ABI_CWindows_CUI_CComposition_CICompositionGeometry* base_g = NULL;
        geom->lpVtbl->QueryInterface(geom, &IID___x_ABI_CWindows_CUI_CComposition_CICompositionGeometry, (void**)&base_g);
        if (base_g) {
            __x_ABI_CWindows_CUI_CComposition_CICompositionGeometricClip* gclip = NULL;
            if (SUCCEEDED(g_comp6->lpVtbl->CreateGeometricClipWithGeometry(g_comp6, base_g, &gclip)) && gclip) {
                __x_ABI_CWindows_CUI_CComposition_CICompositionClip* clip = NULL;
                gclip->lpVtbl->QueryInterface(gclip, &IID___x_ABI_CWindows_CUI_CComposition_CICompositionClip, (void**)&clip);
                if (clip) {
                    vis->lpVtbl->put_Clip(vis, clip);
                    clip->lpVtbl->Release(clip);
                }
                gclip->lpVtbl->Release(gclip);
            }
            base_g->lpVtbl->Release(base_g);
        }
    }

    insert_child(g_glass, (IUnknown*)sprite);
    out->sprite = sprite;
    out->visual = vis;
    out->geom = geom;
    return true;
}

static void place_layer(GlassLayer* l, const PlutoIsland* s, float inset, float scale) {
    if (!l || !l->visual || !l->geom) return;
    float w = (s->w - 2.0f * inset) * scale;
    float h = (s->h - 2.0f * inset) * scale;
    if (w < 0.0f) w = 0.0f;
    if (h < 0.0f) h = 0.0f;
    float r = (s->r - inset) * scale;
    if (r < 0.0f) r = 0.0f;
    if (r > w * 0.5f) r = w * 0.5f;
    if (r > h * 0.5f) r = h * 0.5f;

    __x_ABI_CWindows_CFoundation_CNumerics_CVector3 off = { (s->x + inset) * scale, (s->y + inset) * scale, 0.0f };
    __x_ABI_CWindows_CFoundation_CNumerics_CVector2 sz = { w, h };
    __x_ABI_CWindows_CFoundation_CNumerics_CVector2 rad = { r, r };
    float op = s->o;
    if (op < 0.0f) op = 0.0f;
    if (op > 1.0f) op = 1.0f;

    l->visual->lpVtbl->put_Offset(l->visual, off);
    l->visual->lpVtbl->put_Size(l->visual, sz);
    l->geom->lpVtbl->put_Size(l->geom, sz);
    l->geom->lpVtbl->put_CornerRadius(l->geom, rad);
    l->visual->lpVtbl->put_Opacity(l->visual, op);
}

bool pluto_glass_init(HWND hwnd) {
    PlutoDQOptions dq = { sizeof(PlutoDQOptions), 2 /* DQTYPE_THREAD_CURRENT */, 0 /* DQTAT_COM_NONE */ };
    CreateDispatcherQueueController(dq, &g_dq_controller);

    HSTRING hpv = NULL;
    WindowsCreateString(L"Windows.Foundation.PropertyValue", 32, &hpv);
    RoGetActivationFactory(hpv, &IID___x_ABI_CWindows_CFoundation_CIPropertyValueStatics, (void**)&g_prop_statics);
    WindowsDeleteString(hpv);

    HSTRING hcomp = NULL;
    WindowsCreateString(L"Windows.UI.Composition.Compositor", 33, &hcomp);
    IInspectable* ins = NULL;
    HRESULT hr = RoActivateInstance(hcomp, &ins);
    WindowsDeleteString(hcomp);
    if (FAILED(hr) || !ins) return false;

    hr = ins->lpVtbl->QueryInterface(ins, &IID___x_ABI_CWindows_CUI_CComposition_CICompositor, (void**)&g_comp);
    ins->lpVtbl->QueryInterface(ins, &IID___x_ABI_CWindows_CUI_CComposition_CICompositor2, (void**)&g_comp2);
    ins->lpVtbl->QueryInterface(ins, &IID___x_ABI_CWindows_CUI_CComposition_CICompositor5, (void**)&g_comp5);
    ins->lpVtbl->QueryInterface(ins, &IID___x_ABI_CWindows_CUI_CComposition_CICompositor6, (void**)&g_comp6);
    ins->lpVtbl->Release(ins);
    if (FAILED(hr) || !g_comp) return false;

    IPlutoCompositorDesktopInterop* interop = NULL;
    hr = g_comp->lpVtbl->QueryInterface(g_comp, &PLUTO_IID_ICompositorDesktopInterop, (void**)&interop);
    if (FAILED(hr) || !interop) return false;
    hr = interop->lpVtbl->CreateDesktopWindowTarget(interop, hwnd, FALSE, &g_target);
    interop->lpVtbl->Release(interop);
    if (FAILED(hr) || !g_target) return false;

    __x_ABI_CWindows_CUI_CComposition_CIContainerVisual* root = NULL;
    g_comp->lpVtbl->CreateContainerVisual(g_comp, &root);
    g_comp->lpVtbl->CreateSpriteVisual(g_comp, &g_bg_sprite);
    if (g_bg_sprite) {
        __x_ABI_CWindows_CUI_CColor navy = { 255, 2, 2, 4 };
        __x_ABI_CWindows_CUI_CComposition_CICompositionColorBrush* cb = NULL;
        if (SUCCEEDED(g_comp->lpVtbl->CreateColorBrushWithColor(g_comp, navy, &cb)) && cb) {
            __x_ABI_CWindows_CUI_CComposition_CICompositionBrush* b = NULL;
            cb->lpVtbl->QueryInterface(cb, &IID___x_ABI_CWindows_CUI_CComposition_CICompositionBrush, (void**)&b);
            if (b) {
                g_bg_sprite->lpVtbl->put_Brush(g_bg_sprite, b);
                b->lpVtbl->Release(b);
            }
            cb->lpVtbl->Release(cb);
        }
        g_bg_sprite->lpVtbl->QueryInterface(g_bg_sprite, &IID___x_ABI_CWindows_CUI_CComposition_CIVisual, (void**)&g_bg_vis);
    }

    g_comp->lpVtbl->CreateContainerVisual(g_comp, &g_pages);
    g_comp->lpVtbl->CreateContainerVisual(g_comp, &g_glass);
    g_comp->lpVtbl->CreateContainerVisual(g_comp, &g_ui);

    insert_child(root, (IUnknown*)g_bg_sprite);
    insert_child(root, (IUnknown*)g_pages);
    insert_child(root, (IUnknown*)g_glass);
    insert_child(root, (IUnknown*)g_ui);

    __x_ABI_CWindows_CUI_CComposition_CICompositionTarget* ct = NULL;
    if (SUCCEEDED(g_target->lpVtbl->QueryInterface(g_target, &IID___x_ABI_CWindows_CUI_CComposition_CICompositionTarget, (void**)&ct)) && ct) {
        __x_ABI_CWindows_CUI_CComposition_CIVisual* rvis = NULL;
        root->lpVtbl->QueryInterface(root, &IID___x_ABI_CWindows_CUI_CComposition_CIVisual, (void**)&rvis);
        if (rvis) {
            ct->lpVtbl->put_Root(ct, rvis);
            rvis->lpVtbl->Release(rvis);
        }
        ct->lpVtbl->Release(ct);
    }
    if (root) root->lpVtbl->Release(root);
    return true;
}

void pluto_glass_resize(int w, int h) {
    if (!g_bg_vis) return;
    __x_ABI_CWindows_CFoundation_CNumerics_CVector2 sz = { (float)w, (float)h };
    g_bg_vis->lpVtbl->put_Size(g_bg_vis, sz);
}

IUnknown* pluto_glass_ui_visual(void) {
    return (IUnknown*)g_ui;
}

IUnknown* pluto_glass_new_page_visual(void) {
    if (!g_comp || !g_pages) return NULL;
    __x_ABI_CWindows_CUI_CComposition_CIContainerVisual* v = NULL;
    if (FAILED(g_comp->lpVtbl->CreateContainerVisual(g_comp, &v)) || !v) return NULL;
    pluto_glass_set_page_visible((IUnknown*)v, false);
    insert_child(g_pages, (IUnknown*)v);
    return (IUnknown*)v;
}

void pluto_glass_remove_page_visual(IUnknown* visual) {
    if (!g_pages || !visual) return;
    __x_ABI_CWindows_CUI_CComposition_CIVisualCollection* col = NULL;
    __x_ABI_CWindows_CUI_CComposition_CIVisual* vis = NULL;
    if (SUCCEEDED(g_pages->lpVtbl->get_Children(g_pages, &col)) && col) {
        if (SUCCEEDED(visual->lpVtbl->QueryInterface(visual, &IID___x_ABI_CWindows_CUI_CComposition_CIVisual, (void**)&vis)) && vis) {
            col->lpVtbl->Remove(col, vis);
            vis->lpVtbl->Release(vis);
        }
        col->lpVtbl->Release(col);
    }
    visual->lpVtbl->Release(visual);
}

void pluto_glass_set_page_visible(IUnknown* visual, bool visible) {
    if (!visual) return;
    __x_ABI_CWindows_CUI_CComposition_CIVisual* vis = NULL;
    if (SUCCEEDED(visual->lpVtbl->QueryInterface(visual, &IID___x_ABI_CWindows_CUI_CComposition_CIVisual, (void**)&vis)) && vis) {
        vis->lpVtbl->put_IsVisible(vis, visible ? TRUE : FALSE);
        vis->lpVtbl->Release(vis);
    }
}

void pluto_glass_update_islands(const PlutoIsland* islands, uint32_t count, float scale) {
    for (uint32_t i = 0; i < g_island_count; i++) {
        bool present = false;
        for (uint32_t j = 0; j < count; j++) {
            if (strcmp(g_islands[i].id, islands[j].id) == 0) {
                present = true;
                break;
            }
        }
        if (!present) {
            if (g_islands[i].rim.visual) g_islands[i].rim.visual->lpVtbl->put_Opacity(g_islands[i].rim.visual, 0.0f);
            if (g_islands[i].body.visual) g_islands[i].body.visual->lpVtbl->put_Opacity(g_islands[i].body.visual, 0.0f);
        }
    }
    for (uint32_t j = 0; j < count; j++) {
        const PlutoIsland* s = &islands[j];
        if (!isfinite(s->x) || !isfinite(s->y) || !isfinite(s->w) || !isfinite(s->h) || !isfinite(s->r) || !isfinite(s->o)) {
            continue;
        }
        IslandSlot* slot = NULL;
        for (uint32_t i = 0; i < g_island_count; i++) {
            if (strcmp(g_islands[i].id, s->id) == 0) {
                slot = &g_islands[i];
                break;
            }
        }
        if (!slot && g_island_count < 48) {
            slot = &g_islands[g_island_count++];
            strncpy(slot->id, s->id, sizeof(slot->id) - 1);
            slot->id[sizeof(slot->id) - 1] = '\0';
            create_glass_layer(2.5f, 1.9f, &slot->rim);
            create_glass_layer(16.0f, 1.6f, &slot->body);
        }
        if (slot) {
            place_layer(&slot->rim, s, 0.0f, scale);
            place_layer(&slot->body, s, 2.5f, scale);
        }
    }
}

void pluto_glass_shutdown(void) {
    for (uint32_t i = 0; i < g_island_count; i++) {
        if (g_islands[i].rim.geom) g_islands[i].rim.geom->lpVtbl->Release(g_islands[i].rim.geom);
        if (g_islands[i].rim.visual) g_islands[i].rim.visual->lpVtbl->Release(g_islands[i].rim.visual);
        if (g_islands[i].rim.sprite) g_islands[i].rim.sprite->lpVtbl->Release(g_islands[i].rim.sprite);
        if (g_islands[i].body.geom) g_islands[i].body.geom->lpVtbl->Release(g_islands[i].body.geom);
        if (g_islands[i].body.visual) g_islands[i].body.visual->lpVtbl->Release(g_islands[i].body.visual);
        if (g_islands[i].body.sprite) g_islands[i].body.sprite->lpVtbl->Release(g_islands[i].body.sprite);
    }
    g_island_count = 0;
    if (g_ui) { g_ui->lpVtbl->Release(g_ui); g_ui = NULL; }
    if (g_glass) { g_glass->lpVtbl->Release(g_glass); g_glass = NULL; }
    if (g_pages) { g_pages->lpVtbl->Release(g_pages); g_pages = NULL; }
    if (g_bg_vis) { g_bg_vis->lpVtbl->Release(g_bg_vis); g_bg_vis = NULL; }
    if (g_bg_sprite) { g_bg_sprite->lpVtbl->Release(g_bg_sprite); g_bg_sprite = NULL; }
    if (g_target) { g_target->lpVtbl->Release(g_target); g_target = NULL; }
    if (g_comp6) { g_comp6->lpVtbl->Release(g_comp6); g_comp6 = NULL; }
    if (g_comp5) { g_comp5->lpVtbl->Release(g_comp5); g_comp5 = NULL; }
    if (g_comp2) { g_comp2->lpVtbl->Release(g_comp2); g_comp2 = NULL; }
    if (g_comp) { g_comp->lpVtbl->Release(g_comp); g_comp = NULL; }
    if (g_prop_statics) { g_prop_statics->lpVtbl->Release(g_prop_statics); g_prop_statics = NULL; }
    if (g_dq_controller) { g_dq_controller->lpVtbl->Release(g_dq_controller); g_dq_controller = NULL; }
}

/* FFI entry for Blood to push glass island boxes */
void pluto_glass_set_island_begin(void) {
    /* Handled in batch via pluto_glass_apply */
}

static PlutoIsland g_pending_islands[48];
static uint32_t g_pending_count = 0;

void pluto_glass_clear_pending(void) {
    g_pending_count = 0;
}

void pluto_glass_push_pending(const char* id, float x, float y, float w, float h, float r, float o) {
    if (g_pending_count >= 48 || !id) return;
    PlutoIsland* p = &g_pending_islands[g_pending_count++];
    strncpy(p->id, id, sizeof(p->id) - 1);
    p->id[sizeof(p->id) - 1] = '\0';
    p->x = x; p->y = y; p->w = w; p->h = h; p->r = r; p->o = o;
}

void pluto_glass_commit(void) {
    pluto_glass_update_islands(g_pending_islands, g_pending_count, g_scale);
}
