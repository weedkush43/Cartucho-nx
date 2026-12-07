#include "CartridgeSlotView.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace xciflow {
namespace {

inline float easeOutCubic(float t) {
    t = std::clamp(t, 0.f, 1.f);
    const float u = 1.f - t;
    return 1.f - u * u * u;
}

inline nxui::Color resolveAccent(const nxui::Color& in) {
    if (in.a <= 0.01f) return CartridgeSlotView::defaultAccent();
    return nxui::Color(
        std::clamp(in.r, 0.f, 1.f),
        std::clamp(in.g, 0.f, 1.f),
        std::clamp(in.b, 0.f, 1.f),
        1.f);
}

inline nxui::Color mixWhite(const nxui::Color& c, float t, float alpha) {
    t = std::clamp(t, 0.f, 1.f);
    return nxui::Color(
        c.r + (1.f - c.r) * t,
        c.g + (1.f - c.g) * t,
        c.b + (1.f - c.b) * t,
        alpha);
}

// Draws a smooth polyline with rounded joints (small circles at intermediate points)
// so glowing neon edges never show miter gaps or sharp kinks at corners.
[[maybe_unused]] void drawPolyline(nxui::Renderer& r, const nxui::Vec2* pts, int count,
                  const nxui::Color& col, float thickness) {
    if (count < 2 || col.a <= 0.002f || thickness <= 0.f) return;
    const float halfT = thickness * 0.5f;
    for (int i = 0; i < count - 1; ++i) {
        r.drawLine(pts[i], pts[i + 1], col, thickness);
    }
    for (int i = 0; i < count; ++i) {
        r.drawCircle(pts[i], halfT, col, 10);
    }
}

// Builds the perspective U-shaped front/side rim with smooth rounded front corners:
//   back-left -> angled left side -> rounded front-left -> front edge ->
//   rounded front-right -> angled right side -> back-right
[[maybe_unused]] int buildFrontRimPoints(const CartridgeSlotView::Layout& L, std::array<nxui::Vec2, 16>& out) {
    const float cx = L.centerX;
    const float topY = L.backY;
    const float botY = L.frontY;
    const float topHW = L.backHalfW;
    const float botHW = L.frontHalfW;
    const float r = std::min(L.cornerR, (botY - topY) * 0.42f);

    const float dx = botHW - topHW;
    const float dy = std::max(1.f, botY - topY);
    const float sideLen = std::sqrt(dx * dx + dy * dy);
    const float ux = dx / sideLen; // unit vector pointing down-outward along side
    const float uy = dy / sideLen;

    const nxui::Vec2 blCorner{cx - botHW, botY};
    const nxui::Vec2 blIn{blCorner.x + ux * r, blCorner.y - uy * r};
    const nxui::Vec2 blOut{blCorner.x + r, botY};

    const nxui::Vec2 brCorner{cx + botHW, botY};
    const nxui::Vec2 brIn{brCorner.x - r, botY};
    const nxui::Vec2 brOut{brCorner.x - ux * r, brCorner.y - uy * r};

    auto quadBezier = [](const nxui::Vec2& p0, const nxui::Vec2& p1, const nxui::Vec2& p2, float t) {
        const float u = 1.f - t;
        return nxui::Vec2{
            u * u * p0.x + 2.f * u * t * p1.x + t * t * p2.x,
            u * u * p0.y + 2.f * u * t * p1.y + t * t * p2.y,
        };
    };

    int n = 0;
    out[n++] = {cx - topHW, topY};
    out[n++] = blIn;
    out[n++] = quadBezier(blIn, blCorner, blOut, 0.33f);
    out[n++] = quadBezier(blIn, blCorner, blOut, 0.67f);
    out[n++] = blOut;
    out[n++] = brIn;
    out[n++] = quadBezier(brIn, brCorner, brOut, 0.33f);
    out[n++] = quadBezier(brIn, brCorner, brOut, 0.67f);
    out[n++] = brOut;
    out[n++] = {cx + topHW, topY};
    return n;
}

[[maybe_unused]] void drawFilledTrapezoid(nxui::Renderer& r, float cx, float topY, float botY,
                         float topHW, float botHW, const nxui::Color& col) {
    if (col.a <= 0.002f) return;
    const nxui::Vec2 tl{cx - topHW, topY};
    const nxui::Vec2 tr{cx + topHW, topY};
    const nxui::Vec2 br{cx + botHW, botY};
    const nxui::Vec2 bl{cx - botHW, botY};
    r.drawTriangle(tl, tr, br, col);
    r.drawTriangle(tl, br, bl, col);
}

} // namespace

// ---------------------------------------------------------------------------
// SlotParticlePool (zero-allocation fixed object pool)
// ---------------------------------------------------------------------------

float SlotParticlePool::nextRand01() {
    std::uint32_t x = m_rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    m_rng = x ? x : 0xA341316Cu;
    return static_cast<float>(m_rng & 0x00FFFFFFu) * (1.f / 16777216.f);
}

void SlotParticlePool::clear() {
    for (auto& pt : m_pool) {
        pt.active = false;
    }
    m_activeCount = 0;
}

void SlotParticlePool::emitBurst(float centerX, float cutY, float cartW, float scaleY,
                                 const nxui::Color& accent, int count) {
    const nxui::Color col = resolveAccent(accent);
    const int spawnN = std::clamp(count, 25, std::min(40, kCapacity));
    const float halfSpan = std::max(40.f, cartW * 0.50f);

    // Clear previous burst cleanly so rapid re-triggers never stack or double-allocate
    clear();

    for (int i = 0; i < spawnN; ++i) {
        Particle& pt = m_pool[static_cast<std::size_t>(i)];

        // Stratified horizontal placement across the slot mouth with organic jitter
        // so particles fan symmetrically upward and outward to both sides in a clean arc.
        const float baseU = (spawnN > 1)
            ? (2.f * (static_cast<float>(i) + 0.5f) / static_cast<float>(spawnN) - 1.f)
            : 0.f;
        const float jitterU = (nextRand01() - 0.5f) * 0.22f;
        const float u = std::clamp(baseU + jitterU, -1.04f, 1.04f);

        pt.active = true;
        pt.x = centerX + u * halfSpan;
        pt.y = cutY + (nextRand01() - 0.5f) * 6.f * scaleY;

        // Fan outward laterally proportional to u, with strong upward fountain impulse
        const float sideSpeed = (92.f + 98.f * nextRand01()) * scaleY;
        const float randVx = (nextRand01() - 0.5f) * 58.f * scaleY;
        pt.vx = u * sideSpeed + randVx;

        // Arc profile: highest near the middle/inner rim, sweeping outward at the flanks
        const float archBoost = 1.f - 0.30f * std::abs(u);
        pt.vy = -(138.f + 148.f * nextRand01()) * archBoost * scaleY;

        pt.age = 0.f;
        pt.life = 0.66f + 0.24f * nextRand01(); // ~0.78s average fade-out
        pt.radius = (2.0f + 2.3f * nextRand01()) * scaleY;
        pt.coreMix = (nextRand01() < 0.35f) ? (0.45f + 0.30f * nextRand01()) : (0.12f + 0.18f * nextRand01());
        pt.color = col;
    }
    m_activeCount = spawnN;
}

void SlotParticlePool::update(float dt) {
    if (m_activeCount <= 0 || dt <= 0.f) return;
    const float clampedDt = std::min(dt, 0.05f);
    const float drag = std::exp(-1.75f * clampedDt);
    constexpr float kGravity = 290.f;

    int alive = 0;
    for (auto& pt : m_pool) {
        if (!pt.active) continue;
        pt.age += clampedDt;
        if (pt.age >= pt.life) {
            pt.active = false;
            continue;
        }
        pt.vx *= drag;
        pt.vy += kGravity * clampedDt;
        pt.x += pt.vx * clampedDt;
        pt.y += pt.vy * clampedDt;
        ++alive;
    }
    m_activeCount = alive;
}

void SlotParticlePool::draw(nxui::Renderer& r, const nxui::Texture* glowTex, float alpha) const {
    if (m_activeCount <= 0 || alpha <= 0.01f) return;

    for (const auto& pt : m_pool) {
        if (!pt.active) continue;
        const float t = std::clamp(pt.age / std::max(0.05f, pt.life), 0.f, 1.f);
        const float fadeIn = std::clamp(pt.age / 0.045f, 0.f, 1.f);
        const float fadeOut = std::pow(1.f - t, 1.65f);
        const float a = fadeIn * fadeOut * alpha;
        if (a <= 0.008f) continue;

        const float rad = pt.radius * (1.f - 0.50f * t);
        if (rad <= 0.3f) continue;

        // Soft luminous outer halo (uses precomputed radial texture when available for silky glow)
        if (glowTex && glowTex->valid()) {
            const float haloSz = rad * 7.2f;
            r.drawTexture(glowTex,
                          {pt.x - haloSz * 0.5f, pt.y - haloSz * 0.5f, haloSz, haloSz},
                          pt.color.withAlpha(0.55f * a));
        } else {
            r.drawCircle({pt.x, pt.y}, rad * 2.4f, pt.color.withAlpha(0.28f * a), 12);
        }

        // Crisp glowing particle body + hot white-tinted spark center
        r.drawCircle({pt.x, pt.y}, rad, mixWhite(pt.color, pt.coreMix, 0.94f * a), 12);
        r.drawCircle({pt.x, pt.y}, rad * 0.48f, mixWhite(pt.color, 0.78f, 0.92f * a), 10);
    }
}

// ---------------------------------------------------------------------------
// CartridgeSlotView — Cartucho-nx edition
// A whole Nintendo Switch OLED (Splatoon 3 Edition) rises, centered, at the
// bottom of the screen. The selected cartridge flies to the game-card reader
// on the console's top-right edge, shrinks to its size and slides straight
// down into it. On seating: click, green glow, "INSERTADO" on the console screen.
// ---------------------------------------------------------------------------

namespace {

// Splatoon 3 Edition Joy-Con palette (left: blue -> purple, right: yellow -> green)
const nxui::Color kLeftTop   (0.10f, 0.17f, 0.62f, 1.f);
const nxui::Color kLeftBot   (0.52f, 0.17f, 0.80f, 1.f);
const nxui::Color kRightTop  (0.98f, 0.88f, 0.07f, 1.f);
const nxui::Color kRightBot  (0.25f, 0.87f, 0.36f, 1.f);
const nxui::Color kSeatGreen (0.30f, 1.00f, 0.52f, 1.f);

inline nxui::Color withA(const nxui::Color& c, float a) { return c.withAlpha(std::clamp(a, 0.f, 1.f)); }

struct ConsoleGeom {
    float sy;
    float x, y, w, h;   // whole console incl. Joy-Con, y already offset by the rise
    float jcW;
    float bodyL, bodyR;
    float slotCX, slotHW;
};

ConsoleGeom consoleGeom(const CartridgeSlotView::Layout& L, float vis) {
    ConsoleGeom g{};
    g.sy = L.screenH / 720.f;
    const float rise = (1.f - vis) * (L.screenH - L.consoleY + 30.f * g.sy);
    g.x = L.consoleX;
    g.y = L.consoleY + rise;
    g.w = L.consoleW;
    g.h = L.consoleH;
    g.jcW = L.joyConW;
    g.bodyL = g.x + g.jcW;
    g.bodyR = g.x + g.w - g.jcW;
    g.slotCX = L.centerX;
    g.slotHW = L.slotHW;
    return g;
}

void drawJoyCon(nxui::Renderer& r, float x, float y, float w, float h, float sy,
                const nxui::Color& top, const nxui::Color& bot, const nxui::Color& ink,
                bool left, float a) {
    const float rad = std::min(w * 0.55f, 40.f * sy);
    // rounded outer caps, square inner side (where it rails into the console)
    r.drawRoundedRect({x, y, w, rad * 2.f}, withA(top, a), rad);
    r.drawRoundedRect({x, y + h - rad * 2.f, w, rad * 2.f}, withA(bot, a), rad);
    r.drawGradientRect({x, y + rad, w, std::max(1.f, h - rad * 2.f)}, withA(top, a), withA(bot, a));
    if (left) {
        r.drawRect({x + w - rad, y, rad, rad}, withA(top, a));
        r.drawRect({x + w - rad, y + h - rad, rad, rad}, withA(bot, a));
    } else {
        r.drawRect({x, y, rad, rad}, withA(top, a));
        r.drawRect({x, y + h - rad, rad, rad}, withA(bot, a));
    }

    // Ink splats + white tag (Splatoon graffiti)
    const float sx[6]  = {0.25f, 0.72f, 0.45f, 0.80f, 0.18f, 0.60f};
    const float syy[6] = {0.12f, 0.20f, 0.46f, 0.55f, 0.80f, 0.90f};
    const float sr[6]  = {6.f, 4.f, 7.f, 3.5f, 5.f, 4.5f};
    for (int i = 0; i < 6; ++i) {
        const nxui::Vec2 c{x + w * sx[i], y + h * syy[i]};
        r.drawCircle(c, sr[i] * sy, withA(ink, 0.85f * a), 16);
        r.drawCircle({c.x + sr[i] * sy * 1.4f, c.y + sr[i] * sy}, sr[i] * 0.35f * sy, withA(ink, 0.8f * a), 10);
    }
    const nxui::Color tag(1.f, 1.f, 1.f, 0.7f * a);
    r.drawLine({x + w * 0.22f, y + h * 0.40f}, {x + w * 0.62f, y + h * 0.47f}, tag, 2.2f * sy);
    r.drawLine({x + w * 0.62f, y + h * 0.47f}, {x + w * 0.30f, y + h * 0.56f}, tag, 2.2f * sy);

    const nxui::Color dark(0.08f, 0.08f, 0.09f, a);
    const nxui::Color mid(0.16f, 0.16f, 0.18f, a);
    auto stick = [&](float cx, float cy) {
        r.drawCircle({cx, cy}, 17.f * sy, nxui::Color(0.f, 0.f, 0.f, 0.30f * a), 24);
        r.drawCircle({cx, cy}, 14.f * sy, dark, 24);
        r.drawCircle({cx, cy}, 9.f * sy, mid, 24);
    };
    auto diamond = [&](float cx, float cy) {
        const float d = 12.f * sy, br = 5.5f * sy;
        r.drawCircle({cx, cy - d}, br, dark, 16);
        r.drawCircle({cx, cy + d}, br, dark, 16);
        r.drawCircle({cx - d, cy}, br, dark, 16);
        r.drawCircle({cx + d, cy}, br, dark, 16);
    };
    const float cx = x + w * 0.5f;
    if (left) {
        r.drawRect({x + w * 0.60f, y + h * 0.09f, 10.f * sy, 3.f * sy}, dark);           // minus
        stick(cx, y + h * 0.30f);
        diamond(cx, y + h * 0.62f);                                                       // d-pad
        r.drawRoundedRect({x + w * 0.62f, y + h * 0.84f, 9.f * sy, 9.f * sy}, dark, 2.f * sy); // capture
    } else {
        r.drawRect({x + w * 0.28f, y + h * 0.09f, 10.f * sy, 3.f * sy}, dark);           // plus
        r.drawRect({x + w * 0.28f + 3.5f * sy, y + h * 0.09f - 3.5f * sy, 3.f * sy, 10.f * sy}, dark);
        diamond(cx, y + h * 0.30f);                                                       // ABXY
        stick(cx, y + h * 0.62f);
        r.drawCircle({x + w * 0.38f, y + h * 0.86f}, 5.f * sy, dark, 16);                // home
    }
}

} // namespace

CartridgeSlotView::Layout CartridgeSlotView::computeLayout(float screenW, float screenH,
                                                           float /*cartScreenW*/, float /*cartBottomY*/) {
    Layout L{};
    L.screenW = (screenW > 0.f) ? screenW : 1280.f;
    L.screenH = (screenH > 0.f) ? screenH : 720.f;
    const float sy = L.screenH / 720.f;

    // Switch OLED with Joy-Con is 242 x 102 mm: keep that ratio, centered at the bottom.
    L.consoleW = 560.f * sy;
    L.consoleH = L.consoleW * kConsoleAspect;
    L.consoleX = (L.screenW - L.consoleW) * 0.5f;
    L.consoleY = L.screenH - 18.f * sy - L.consoleH;
    L.joyConW = L.consoleW * kJoyLeftEnd;

    // Game-card reader on the top edge, right side of the body (slightly enlarged
    // over real scale so the cover art is still readable).
    L.cartW = 50.f * sy;
    L.slotHW = L.cartW * 0.5f + 4.f * sy;
    L.centerX = L.consoleX + L.consoleW * kReaderX;

    L.cutY = L.consoleY + 3.f * sy;   // reader mouth = clip line
    L.backY = L.cutY - 10.f * sy;
    L.frontY = L.cutY + 8.f * sy;
    L.backHalfW = L.slotHW;
    L.frontHalfW = L.slotHW;
    L.cornerR = 4.f * sy;
    L.labelY = L.consoleY + L.consoleH * 0.5f;
    return L;
}

void CartridgeSlotView::drawBack(nxui::Renderer& r, const DrawParams& p) const {
    const float vis = easeOutCubic(p.vis);
    if (vis <= 0.005f) return;

    const Layout& L = p.layout;
    const ConsoleGeom g = consoleGeom(L, vis);
    const float sy = g.sy;
    const float a = vis;
    const nxui::Color acc = resolveAccent(p.accent);

    // Soft floor shadow
    if (p.glowTex && p.glowTex->valid()) {
        r.drawTexture(p.glowTex, {g.x - 30.f * sy, g.y + g.h - 30.f * sy, g.w + 60.f * sy, 70.f * sy},
                      nxui::Color(0.f, 0.f, 0.f, 0.55f * a));
    }

    const float lit = std::clamp(p.labelAlpha, 0.f, 1.f);
    if (m_consoleTex && m_consoleTex->valid()) {
        const float tw = static_cast<float>(m_consoleTex->width());
        const float th = static_cast<float>(m_consoleTex->height());
        const float l0 = kJoyLeftEnd, r0 = kJoyRightStart;
        auto tint = [&](const nxui::Color& c) { return nxui::Color(c.r, c.g, c.b, a); };
        // left Joy-Con, body, right Joy-Con (white shells multiplied by the real colour)
        r.drawTextureSub(m_consoleTex, {0.f, 0.f, tw * l0, th}, {g.x, g.y, g.w * l0, g.h}, tint(m_joyLeft));
        r.drawTextureSub(m_consoleTex, {tw * l0, 0.f, tw * (r0 - l0), th},
                         {g.x + g.w * l0, g.y, g.w * (r0 - l0), g.h}, nxui::Color(1.f, 1.f, 1.f, a));
        r.drawTextureSub(m_consoleTex, {tw * r0, 0.f, tw * (1.f - r0), th},
                         {g.x + g.w * r0, g.y, g.w * (1.f - r0), g.h}, tint(m_joyRight));
        if (lit > 0.01f) {
            const nxui::Rect scr{g.x + g.w * kScreenL, g.y + g.h * kScreenT,
                                 g.w * (kScreenR - kScreenL), g.h * (kScreenB - kScreenT)};
            r.drawGradientRect(scr, withA(acc, 0.12f * lit * a), withA(acc, 0.30f * lit * a));
        }
        return;
    }

    // Joy-Con (vector fallback when the picture is missing)
    drawJoyCon(r, g.x, g.y, g.jcW + 2.f * sy, g.h, sy, kLeftTop, kLeftBot, kRightTop, true, a);
    drawJoyCon(r, g.bodyR - 2.f * sy, g.y, g.jcW + 2.f * sy, g.h, sy, kRightTop, kRightBot, kLeftTop, false, a);

    // Body + OLED screen (thin bezel)
    r.drawRect({g.bodyL, g.y, g.bodyR - g.bodyL, g.h}, nxui::Color(0.085f, 0.085f, 0.095f, a));
    r.drawRect({g.bodyL, g.y, g.bodyR - g.bodyL, 1.5f * sy}, nxui::Color(0.26f, 0.26f, 0.29f, a));
    const float bezX = 10.f * sy, bezY = 12.f * sy;
    const nxui::Rect screen{g.bodyL + bezX, g.y + bezY, g.bodyR - g.bodyL - 2.f * bezX, g.h - 2.f * bezY};
    r.drawRect(screen, nxui::Color(0.012f, 0.012f, 0.016f, a));
    // screen picks up the cartridge's colour once it is inside
    if (lit > 0.01f) {
        r.drawGradientRect(screen, withA(acc, 0.10f * lit * a), withA(acc, 0.28f * lit * a));
    }
    r.drawGradientRect({screen.x, screen.y, screen.width, screen.height * 0.35f},
                       nxui::Color(1.f, 1.f, 1.f, 0.05f * a), nxui::Color(1.f, 1.f, 1.f, 0.f));

    // Top edge: power + volume (left), vent, reader flap (right)
    const nxui::Color btn(0.30f, 0.30f, 0.33f, a);
    r.drawRoundedRect({g.bodyL + 16.f * sy, g.y - 3.f * sy, 18.f * sy, 4.f * sy}, btn, 1.5f * sy);
    r.drawRoundedRect({g.bodyL + 42.f * sy, g.y - 3.f * sy, 32.f * sy, 4.f * sy}, btn, 1.5f * sy);
    for (int i = 0; i < 12; ++i) {
        r.drawRect({g.bodyL + 100.f * sy + i * 8.f * sy, g.y + 2.f * sy, 4.f * sy, 1.5f * sy},
                   nxui::Color(0.03f, 0.03f, 0.035f, a));
    }

    // Reader flap, hinged on the top edge, tilts back as the console rises
    const float open = std::clamp(vis * 1.4f - 0.2f, 0.f, 1.f);
    if (open > 0.01f) {
        const float flapH = 12.f * sy * open;
        const float inset = 3.f * sy;
        const nxui::Vec2 bl{g.slotCX - g.slotHW, g.y};
        const nxui::Vec2 br{g.slotCX + g.slotHW, g.y};
        const nxui::Vec2 tr{g.slotCX + g.slotHW - inset, g.y - flapH};
        const nxui::Vec2 tl{g.slotCX - g.slotHW + inset, g.y - flapH};
        const nxui::Color flapCol(0.19f, 0.19f, 0.21f, a);
        r.drawTriangle(bl, br, tr, flapCol);
        r.drawTriangle(bl, tr, tl, flapCol);
        r.drawLine(tl, tr, nxui::Color(0.40f, 0.40f, 0.44f, 0.9f * a), 1.2f * sy);
    }
}

void CartridgeSlotView::drawFront(nxui::Renderer& r, const DrawParams& p) const {
    const float vis = easeOutCubic(p.vis);
    if (vis <= 0.005f) return;

    const Layout& L = p.layout;
    const ConsoleGeom g = consoleGeom(L, vis);
    const float sy = g.sy;
    const float a = vis;
    const float flash = std::clamp(p.impactFlash, 0.f, 1.f);
    const float lit = std::clamp(p.labelAlpha, 0.f, 1.f);
    const float breath = p.mounting ? (0.6f + 0.4f * std::sin(p.timeSec * 6.5f)) : 1.f;

    // Reader mouth: the cartridge disappears into this slit
    r.drawRoundedRect({g.slotCX - g.slotHW, g.y - 2.f * sy, g.slotHW * 2.f, 5.f * sy},
                      nxui::Color(0.01f, 0.01f, 0.012f, a), 1.5f * sy);
    r.drawLine({g.slotCX - g.slotHW, g.y + 3.f * sy}, {g.slotCX + g.slotHW, g.y + 3.f * sy},
               nxui::Color(0.32f, 0.32f, 0.36f, 0.85f * a), 1.f * sy);

    // Seating light: green burst on the click, soft steady glow while inserted
    const float seat = std::min(1.f, 0.9f * flash + 0.25f * lit * breath);
    if (seat > 0.01f) {
        if (p.glowTex && p.glowTex->valid()) {
            const float gw = g.slotHW * (4.0f + 1.5f * flash);
            const float gh = (60.f + 40.f * flash) * sy;
            r.drawTexture(p.glowTex, {g.slotCX - gw * 0.5f, g.y - gh * 0.5f, gw, gh},
                          withA(kSeatGreen, 0.8f * seat * a));
        }
        r.drawLine({g.slotCX - g.slotHW * 0.9f, g.y - 1.f * sy}, {g.slotCX + g.slotHW * 0.9f, g.y - 1.f * sy},
                   withA(mixWhite(kSeatGreen, 0.4f, 1.f), 0.9f * seat * a), 1.5f * sy);
    }

    // "● INSERTADO" in the middle of the console screen
    const float lblAlpha = lit * vis;
    if (lblAlpha > 0.01f && p.labelFont) {
        static const std::string kInsertedText = "INSERTADO";
        const float textScale = 0.80f * sy;
        const nxui::Vec2 tsz = p.labelFont->measure(kInsertedText);
        const float textW = tsz.x * textScale;
        const float textH = tsz.y * textScale;
        const float dotR = 4.5f * sy;
        const float gap = 9.f * sy;
        const float totalW = dotR * 2.f + gap + textW;
        const float midX = g.x + g.w * 0.5f * (kScreenL + kScreenR);
        const float startX = midX - totalW * 0.5f;
        const float labelY = g.y + g.h * 0.5f;
        const nxui::Vec2 dotPos{startX + dotR, labelY};
        r.drawCircle(dotPos, dotR * 2.5f, withA(kSeatGreen, 0.25f * lblAlpha), 16);
        r.drawCircle(dotPos, dotR, mixWhite(kSeatGreen, 0.25f, 0.98f * lblAlpha), 16);
        r.drawText(kInsertedText, {startX + dotR * 2.f + gap, labelY - textH * 0.5f}, p.labelFont,
                   nxui::Color(0.90f, 0.96f, 0.92f, 0.96f * lblAlpha), textScale);
    }
}

} // namespace xciflow
