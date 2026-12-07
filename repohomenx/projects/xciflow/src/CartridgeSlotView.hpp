#pragma once

#include <nxui/core/Font.hpp>
#include <nxui/core/Renderer.hpp>
#include <nxui/core/Texture.hpp>
#include <nxui/core/Types.hpp>

#include <array>
#include <cstdint>

namespace xciflow {

// Fixed-capacity zero-allocation object pool for luminous insertion burst particles.
// Particles erupt upward and outward in a smooth arc from the virtual slot mouth
// upon cartridge seating and fade cleanly over ~0.8s at 60 FPS.
class SlotParticlePool {
public:
    static constexpr int kCapacity = 48;

    struct Particle {
        bool active = false;
        float x = 0.f;
        float y = 0.f;
        float vx = 0.f;
        float vy = 0.f;
        float age = 0.f;
        float life = 0.8f;
        float radius = 2.5f;
        float coreMix = 0.f; // 0 = pure dominant accent, >0 = brighter white-tinted spark
        nxui::Color color{0.0f, 0.824f, 1.0f, 1.0f};
    };

    void clear();
    void emitBurst(float centerX, float cutY, float cartW, float scaleY,
                   const nxui::Color& accent, int count = 34);
    void update(float dt);
    void draw(nxui::Renderer& r, const nxui::Texture* glowTex, float alpha = 1.f) const;
    bool hasActive() const { return m_activeCount > 0; }

private:
    float nextRand01();

    std::array<Particle, kCapacity> m_pool{};
    int m_activeCount = 0;
    std::uint32_t m_rng = 0x5A17C0DEu;
};

// Minimalist dark recessed virtual cartridge slot with dynamic Ambient-Glow-tinted
// neon border, soft upward light projection onto the inserted cartridge, and a
// conditional LED + "INSERTADO" status indicator beneath the slot (no title text).
//
// Rendered in two passes around the clipped center cartridge for accurate Z-order:
//   1. drawBack()  — behind the cartridge (ambient floor glow, dark recessed bay, back walls)
//   2. [Center cartridge drawn with hardware scissor clip at cutY]
//   3. drawFront() — over the cut line (upward glow sheen on cartridge, recessed front lip,
//                    neon U-rim, and conditional "● INSERTADO" indicator)
class CartridgeSlotView {
public:
    // Fallback cyan (#00D2FF) used whenever a cartridge accent color is not yet available
    static inline nxui::Color defaultAccent() {
        return nxui::Color(0.0f, 0.824f, 1.0f, 1.0f);
    }

    struct Layout {
        float screenW = 1280.f;
        float screenH = 720.f;
        float centerX = 640.f;
        float cartW = 264.f;     // Logical screen width of the inserted center cartridge
        float cutY = 600.f;      // Exact vertical clipping line (inner slot mouth)
        float backY = 582.f;     // Rear top edge of the perspective slot opening
        float frontY = 615.f;    // Front bottom edge of the perspective slot rim
        float backHalfW = 148.f; // Half-width at backY (narrower in 3D perspective)
        float frontHalfW = 162.f;// Half-width at frontY (wider in 3D perspective)
        float cornerR = 9.f;     // Smooth rounded corners on the front neon rim
        float labelY = 640.f;    // Vertical center for the "● INSERTADO" status label
        // Cartucho-nx: whole Switch OLED (Splatoon 3) centered at the bottom
        float consoleX = 380.f;  // left edge (incl. Joy-Con)
        float consoleY = 483.f;  // top edge when fully risen (== cutY)
        float consoleW = 520.f;
        float consoleH = 219.f;
        float joyConW = 77.f;
        float slotHW = 34.f;     // half width of the top game-card reader
    };

    struct DrawParams {
        Layout layout{};
        float vis = 0.f;         // 0..1 overall slot visibility (fade in/out)
        float glow = 0.f;        // 0..1 neon glow intensity (ramps up during insertion)
        float impactFlash = 0.f; // 0..1 brief luminous surge synchronized with seating & particles
        float labelAlpha = 0.f;  // 0..1 visibility of "● INSERTADO" (ONLY when actually mounted)
        float timeSec = 0.f;     // Animation clock for subtle breathing shimmer
        bool mounting = false;   // Gentle pulse while async mount is in progress
        nxui::Color accent = defaultAccent(); // Dominant cover color (fallback #00D2FF)
        const nxui::Texture* glowTex = nullptr; // Soft radial texture for smooth ambient glow
        nxui::Font* labelFont = nullptr;        // Font for "INSERTADO" indicator
    };

    // Computes resolution-proportional slot geometry aligned directly beneath the
    // center cartridge so clipping and borders align identically at 720p and 1080p.
    static Layout computeLayout(float screenW, float screenH, float cartScreenW, float cartBottomY);

    void drawBack(nxui::Renderer& r, const DrawParams& p) const;
    void drawFront(nxui::Renderer& r, const DrawParams& p) const;

    // Cartucho-nx: photo-real Switch OLED (white Joy-Con shells, tinted at draw time
    // with the colours the connected Joy-Con report). nullptr -> vector fallback.
    void setConsoleTexture(const nxui::Texture* tex) { m_consoleTex = tex; }
    void setJoyConColors(const nxui::Color& left, const nxui::Color& right) {
        m_joyLeft = left;
        m_joyRight = right;
    }

    // Fractions of the console picture (switch_oled.png, 1040x447)
    static constexpr float kConsoleAspect = 447.f / 1040.f;
    static constexpr float kJoyLeftEnd    = 0.142f;
    static constexpr float kJoyRightStart = 0.861f;
    static constexpr float kReaderX       = 0.769f;
    static constexpr float kScreenL = 0.161f, kScreenR = 0.842f, kScreenT = 0.073f, kScreenB = 0.969f;

private:
    const nxui::Texture* m_consoleTex = nullptr;
    nxui::Color m_joyLeft{0.10f, 0.17f, 0.62f, 1.f};   // Splatoon 3 base colours until HID answers
    nxui::Color m_joyRight{0.98f, 0.88f, 0.07f, 1.f};
};

} // namespace xciflow
