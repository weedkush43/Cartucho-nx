// Cartuchos NX - launcher homebrew con carrusel de cartuchos
// El cartucho elegido se inserta en el lector superior de la Switch y arranca el juego.
// Controles: Izq/Der elegir, A insertar, B cancelar, + salir.

#include <switch.h>
#include <SDL2/SDL.h>
#include <SDL2/SDL_image.h>
#include <SDL2/SDL_ttf.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <string>
#include <vector>

static const int SCREEN_W = 1280;
static const int SCREEN_H = 720;
static const int CART_W = 210;   // proporción real 21x31 mm
static const int CART_H = 310;

struct Game {
    u64 id = 0;
    std::string name;
    SDL_Texture *cart = nullptr;   // textura del cartucho ya armada
};

enum State { BROWSE, TO_CONSOLE, FLAP_OPEN, INSERTING, SEATED, LAUNCH, ERROR_MSG };

static SDL_Renderer *R = nullptr;
static TTF_Font *fontBig = nullptr, *fontMed = nullptr, *fontSmall = nullptr;

// ---------------------------------------------------------------- utilidades
static float clamp01(float t) { return t < 0 ? 0 : (t > 1 ? 1 : t); }
static float easeInOut(float t) { t = clamp01(t); return t < 0.5f ? 4*t*t*t : 1 - powf(-2*t + 2, 3) / 2; }
static float easeOut(float t) { t = clamp01(t); return 1 - powf(1 - t, 3); }

static void fillRoundRect(int x, int y, int w, int h, int r, SDL_Color c) {
    SDL_SetRenderDrawColor(R, c.r, c.g, c.b, c.a);
    for (int i = 0; i < h; i++) {
        int dy = 0;
        if (i < r) dy = r - i;
        else if (i >= h - r) dy = i - (h - r - 1);
        int dx = 0;
        if (dy > 0) dx = r - (int)sqrtf((float)(r*r - dy*dy));
        SDL_RenderDrawLine(R, x + dx, y + i, x + w - 1 - dx, y + i);
    }
}

static void fillRect(int x, int y, int w, int h, SDL_Color c) {
    SDL_SetRenderDrawColor(R, c.r, c.g, c.b, c.a);
    SDL_Rect rc = {x, y, w, h};
    SDL_RenderFillRect(R, &rc);
}

static void drawText(TTF_Font *f, const std::string &s, int x, int y, SDL_Color c, bool center = false, int maxW = 0) {
    if (!f || s.empty()) return;
    SDL_Surface *surf = maxW > 0 ? TTF_RenderUTF8_Blended_Wrapped(f, s.c_str(), c, maxW)
                                 : TTF_RenderUTF8_Blended(f, s.c_str(), c);
    if (!surf) return;
    SDL_Texture *t = SDL_CreateTextureFromSurface(R, surf);
    SDL_Rect d = {center ? x - surf->w / 2 : x, y, surf->w, surf->h};
    SDL_RenderCopy(R, t, nullptr, &d);
    SDL_DestroyTexture(t);
    SDL_FreeSurface(surf);
}

// ---------------------------------------------------------------- juegos instalados
static SDL_Texture *buildCartTexture(SDL_Texture *icon, const std::string &name) {
    SDL_Texture *t = SDL_CreateTexture(R, SDL_PIXELFORMAT_RGBA8888, SDL_TEXTUREACCESS_TARGET, CART_W, CART_H);
    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    SDL_SetRenderTarget(R, t);
    SDL_SetRenderDrawColor(R, 0, 0, 0, 0);
    SDL_RenderClear(R);

    // carcasa
    fillRoundRect(0, 0, CART_W, CART_H, 16, {44, 44, 48, 255});
    fillRoundRect(3, 3, CART_W - 6, CART_H - 6, 14, {58, 58, 63, 255});
    // muesca superior izquierda (como el cartucho real)
    SDL_SetRenderDrawBlendMode(R, SDL_BLENDMODE_NONE);
    fillRect(0, 0, 22, 18, {0, 0, 0, 0});
    SDL_SetRenderDrawBlendMode(R, SDL_BLENDMODE_BLEND);
    // etiqueta
    fillRoundRect(14, 30, CART_W - 28, 236, 8, {245, 245, 245, 255});
    fillRect(14, 30, CART_W - 28, 24, {230, 0, 18, 255});
    drawText(fontSmall, "NINTENDO SWITCH", CART_W / 2, 32, {255, 255, 255, 255}, true);
    if (icon) {
        SDL_Rect d = {22, 60, CART_W - 44, CART_W - 44};
        SDL_RenderCopy(R, icon, nullptr, &d);
    }
    drawText(fontSmall, name.size() > 24 ? name.substr(0, 22) + "..." : name, CART_W / 2, 232, {30, 30, 30, 255}, true);
    // estrías inferiores
    for (int i = 0; i < 4; i++) fillRect(40, 278 + i * 7, CART_W - 80, 3, {38, 38, 42, 255});

    SDL_SetRenderTarget(R, nullptr);
    return t;
}

static std::vector<Game> loadGames() {
    std::vector<Game> games;
    NsApplicationRecord recs[256];
    s32 count = 0;
    if (R_FAILED(nsListApplicationRecord(recs, 256, 0, &count))) return games;

    NsApplicationControlData *ctl = (NsApplicationControlData *)malloc(sizeof(NsApplicationControlData));
    for (s32 i = 0; i < count; i++) {
        u64 size = 0;
        memset(ctl, 0, sizeof(*ctl));
        if (R_FAILED(nsGetApplicationControlData(NsApplicationControlSource_Storage, recs[i].application_id,
                                                 ctl, sizeof(*ctl), &size)))
            continue;
        Game g;
        g.id = recs[i].application_id;
        NacpLanguageEntry *lang = nullptr;
        if (R_SUCCEEDED(nacpGetLanguageEntry(&ctl->nacp, &lang)) && lang) g.name = lang->name;
        if (g.name.empty()) g.name = "Juego";

        SDL_Texture *icon = nullptr;
        size_t iconSize = size > sizeof(ctl->nacp) ? size - sizeof(ctl->nacp) : 0;
        if (iconSize) {
            SDL_RWops *rw = SDL_RWFromMem(ctl->icon, (int)iconSize);
            SDL_Surface *s = IMG_Load_RW(rw, 1);
            if (s) { icon = SDL_CreateTextureFromSurface(R, s); SDL_FreeSurface(s); }
        }
        g.cart = buildCartTexture(icon, g.name);
        if (icon) SDL_DestroyTexture(icon);
        games.push_back(g);
    }
    free(ctl);
    return games;
}

// ---------------------------------------------------------------- escenas
static void drawBackground() {
    for (int y = 0; y < SCREEN_H; y++) {
        float t = (float)y / SCREEN_H;
        SDL_SetRenderDrawColor(R, (Uint8)(18 + 10 * t), (Uint8)(22 + 12 * t), (Uint8)(40 + 20 * t), 255);
        SDL_RenderDrawLine(R, 0, y, SCREEN_W, y);
    }
}

static void drawCart(SDL_Texture *t, float cx, float cy, float scale, Uint8 alpha) {
    int w = (int)(CART_W * scale), h = (int)(CART_H * scale);
    SDL_Rect d = {(int)(cx - w / 2), (int)(cy - h / 2), w, h};
    SDL_SetTextureAlphaMod(t, alpha);
    SDL_RenderCopy(R, t, nullptr, &d);
}

static void drawCarousel(const std::vector<Game> &games, float pos, int sel, Uint8 alpha) {
    // de atrás hacia adelante para que el elegido quede encima
    std::vector<int> order;
    for (int i = 0; i < (int)games.size(); i++) order.push_back(i);
    std::sort(order.begin(), order.end(), [&](int a, int b) { return fabsf(a - pos) > fabsf(b - pos); });
    for (int i : order) {
        float off = i - pos;
        if (fabsf(off) > 4.5f) continue;
        float scale = 1.25f - 0.12f * fminf(fabsf(off), 3.0f);
        float x = SCREEN_W / 2 + off * 230.0f;
        float y = 330 + fabsf(off) * 12.0f;
        Uint8 a = (Uint8)(alpha * (1.0f - 0.18f * fminf(fabsf(off), 4.0f)));
        drawCart(games[i].cart, x, y, scale, a);
    }
    if (sel >= 0 && sel < (int)games.size()) {
        SDL_Color c = {255, 255, 255, alpha};
        drawText(fontBig, games[sel].name, SCREEN_W / 2, 560, c, true);
    }
    drawText(fontSmall, "Izq/Der elegir    (A) Insertar    (+) Salir", SCREEN_W / 2, 680, {170, 180, 200, alpha}, true);
}

// borde superior de la Switch visto de frente, con el lector de cartuchos
static const int CONSOLE_TOP = 430;
static const int SLOT_W = 300;
static const int SLOT_X = SCREEN_W / 2 + 120;   // el lector está a la derecha del centro
static void drawConsole(int yOff, float flapOpen) {
    int top = CONSOLE_TOP + yOff;
    // cuerpo
    fillRoundRect(80, top, SCREEN_W - 160, SCREEN_H - top + 40, 30, {36, 36, 40, 255});
    fillRect(80, top + 40, SCREEN_W - 160, SCREEN_H, {36, 36, 40, 255});
    fillRect(110, top + 70, SCREEN_W - 220, SCREEN_H, {12, 12, 14, 255});   // pantalla apagada
    // botón de encendido y volumen
    fillRoundRect(170, top - 8, 60, 12, 5, {70, 70, 76, 255});
    fillRoundRect(260, top - 8, 46, 12, 5, {70, 70, 76, 255});
    fillRoundRect(316, top - 8, 46, 12, 5, {70, 70, 76, 255});
    // rejillas de ventilación
    for (int i = 0; i < 14; i++) fillRect(400 + i * 16, top + 12, 8, 18, {24, 24, 27, 255});
    // conector de audífonos
    fillRoundRect(SCREEN_W - 230, top + 10, 22, 22, 11, {15, 15, 17, 255});
    // ranura
    int sx = SLOT_X - SLOT_W / 2;
    fillRoundRect(sx - 10, top - 4, SLOT_W + 20, 36, 8, {28, 28, 31, 255});
    fillRect(sx, top + 2, SLOT_W, 20, {6, 6, 8, 255});
    // tapa: cerrada cubre la ranura, al abrir se inclina hacia atrás (se ve más fina y sube)
    int flapH = (int)(26 * (1.0f - flapOpen)) + 4;
    int flapY = top - (int)(10 * flapOpen);
    fillRoundRect(sx - 4, flapY, SLOT_W + 8, flapH, 6, {54, 54, 60, 255});
}

static void drawInsertingCart(SDL_Texture *cart, int yOff, float t) {
    // el cartucho baja vertical hacia el lector; se recorta todo lo que quede dentro
    float scale = (SLOT_W - 30) / (float)CART_W;
    int h = (int)(CART_H * scale);
    int top = CONSOLE_TOP + yOff;
    float startY = -h - 20;
    float endY = top + 2 - h * 0.12f;   // al final sólo asoma ~12 %
    float y = startY + (endY - startY) * t;
    SDL_Rect clip = {0, 0, SCREEN_W, top + 4};
    SDL_RenderSetClipRect(R, &clip);
    SDL_Rect d = {SLOT_X - (int)(CART_W * scale) / 2, (int)y, (int)(CART_W * scale), h};
    SDL_SetTextureAlphaMod(cart, 255);
    SDL_RenderCopy(R, cart, nullptr, &d);
    SDL_RenderSetClipRect(R, nullptr);
}

// ---------------------------------------------------------------- main
int main(int argc, char **argv) {
    nsInitialize();
    plInitialize(PlServiceType_User);

    SDL_Init(SDL_INIT_VIDEO);
    IMG_Init(IMG_INIT_JPG | IMG_INIT_PNG);
    TTF_Init();
    SDL_Window *win = SDL_CreateWindow("Cartuchos NX", 0, 0, SCREEN_W, SCREEN_H, 0);
    R = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC | SDL_RENDERER_TARGETTEXTURE);
    SDL_SetRenderDrawBlendMode(R, SDL_BLENDMODE_BLEND);

    PlFontData font;
    if (R_SUCCEEDED(plGetSharedFontByType(&font, PlSharedFontType_Standard))) {
        fontBig = TTF_OpenFontRW(SDL_RWFromMem(font.address, font.size), 1, 34);
        fontMed = TTF_OpenFontRW(SDL_RWFromMem(font.address, font.size), 1, 24);
        fontSmall = TTF_OpenFontRW(SDL_RWFromMem(font.address, font.size), 1, 15);
    }

    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);

    std::vector<Game> games = loadGames();
    int sel = 0;
    float pos = 0;
    State st = BROWSE;
    float stT = 0;                 // tiempo dentro del estado (s)
    u64 launchId = 0;
    std::string errMsg;
    bool running = true;
    Uint32 last = SDL_GetTicks();

    auto go = [&](State s) { st = s; stT = 0; };

    while (running && appletMainLoop()) {
        Uint32 now = SDL_GetTicks();
        float dt = (now - last) / 1000.0f;
        last = now;
        stT += dt;

        padUpdate(&pad);
        u64 down = padGetButtonsDown(&pad);
        if (down & HidNpadButton_Plus) break;

        // ---- lógica
        switch (st) {
        case BROWSE:
            if (!games.empty()) {
                if (down & (HidNpadButton_AnyRight)) sel = (sel + 1) % games.size();
                if (down & (HidNpadButton_AnyLeft)) sel = (sel + games.size() - 1) % games.size();
                if (down & HidNpadButton_A) { launchId = games[sel].id; go(TO_CONSOLE); }
            }
            break;
        case TO_CONSOLE: if (stT > 0.55f) go(FLAP_OPEN); break;
        case FLAP_OPEN:  if (stT > 0.30f) go(INSERTING); break;
        case INSERTING:  if (stT > 1.00f) go(SEATED); break;
        case SEATED:     if (stT > 0.90f) go(LAUNCH); break;
        case LAUNCH:
            if (stT > 0.45f) {
                Result rc = appletRequestLaunchApplication(launchId, nullptr);
                if (R_SUCCEEDED(rc)) { running = false; }
                else {
                    char buf[160];
                    snprintf(buf, sizeof(buf), "No se pudo arrancar (0x%x). Abre Cartuchos NX como forwarder o con R sobre un juego.", rc);
                    errMsg = buf;
                    go(ERROR_MSG);
                }
            }
            break;
        case ERROR_MSG: if (down & (HidNpadButton_A | HidNpadButton_B)) go(BROWSE); break;
        }
        if ((down & HidNpadButton_B) && st != BROWSE && st != LAUNCH && st != ERROR_MSG) go(BROWSE);

        pos += (sel - pos) * fminf(1.0f, dt * 12.0f);

        // ---- dibujo
        drawBackground();
        if (games.empty()) {
            drawText(fontMed, "No se encontraron juegos instalados.", SCREEN_W / 2, 330, {255, 255, 255, 255}, true);
        } else if (st == BROWSE || st == ERROR_MSG) {
            drawCarousel(games, pos, sel, 255);
            if (st == ERROR_MSG) {
                fillRect(0, 0, SCREEN_W, SCREEN_H, {0, 0, 0, 190});
                drawText(fontMed, errMsg, SCREEN_W / 2, 300, {255, 120, 120, 255}, true, 900);
                drawText(fontSmall, "(A) Volver", SCREEN_W / 2, 420, {200, 200, 200, 255}, true);
            }
        } else {
            SDL_Texture *cart = games[sel].cart;
            float k = st == TO_CONSOLE ? easeOut(stT / 0.55f) : 1.0f;
            if (st == TO_CONSOLE) drawCarousel(games, pos, -1, (Uint8)(255 * (1 - k)));
            int yOff = (int)((1 - k) * 320);
            float flap = st == TO_CONSOLE ? 0 : (st == FLAP_OPEN ? easeOut(stT / 0.30f) : 1.0f);
            float ins = st == INSERTING ? easeInOut(stT / 1.0f) : (st == TO_CONSOLE || st == FLAP_OPEN ? 0.0f : 1.0f);
            // "clic": pequeño rebote de la consola justo al encajar
            if (st == SEATED && stT < 0.18f) yOff += (int)(sinf(stT / 0.18f * 3.14159f) * 6);
            if (st != TO_CONSOLE || k > 0.6f) drawInsertingCart(cart, yOff, ins);
            drawConsole(yOff, flap);
            if (st == SEATED || st == LAUNCH) {
                drawText(fontBig, games[sel].name, SCREEN_W / 2, 140, {255, 255, 255, 255}, true);
                fillRoundRect(SLOT_X - 6, CONSOLE_TOP + yOff + 40, 12, 12, 6, {80, 220, 120, 255});   // LED
            }
            if (st == LAUNCH) fillRect(0, 0, SCREEN_W, SCREEN_H, {0, 0, 0, (Uint8)(255 * clamp01(stT / 0.45f))});
        }
        SDL_RenderPresent(R);
    }

    for (auto &g : games) if (g.cart) SDL_DestroyTexture(g.cart);
    if (fontBig) TTF_CloseFont(fontBig);
    if (fontMed) TTF_CloseFont(fontMed);
    if (fontSmall) TTF_CloseFont(fontSmall);
    SDL_DestroyRenderer(R);
    SDL_DestroyWindow(win);
    TTF_Quit();
    IMG_Quit();
    SDL_Quit();
    plExit();
    nsExit();
    return 0;
}
