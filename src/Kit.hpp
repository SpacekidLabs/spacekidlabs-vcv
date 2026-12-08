#pragma once
// The SpaceKidLabs Rack family kit, the code side of scripts/kit.py: colours, text, knobs and
// jacks shared by every module. Two looks: dark (MARBLE) and bright (FAX).
#include "plugin.hpp"

namespace kit {

enum Look { DARK, BRIGHT };

static const NVGcolor DARK_INK = nvgRGB(226, 224, 218);
static const NVGcolor DARK_SUB = nvgRGB(190, 188, 182);
static const NVGcolor BRIGHT_INK = nvgRGB(28, 28, 28);
static const NVGcolor BRIGHT_SUB = nvgRGB(85, 83, 78);
static const NVGcolor RED = nvgRGB(190, 58, 46);

inline NVGcolor ink(Look l) { return l == DARK ? DARK_INK : BRIGHT_INK; }
inline NVGcolor sub(Look l) { return l == DARK ? DARK_SUB : BRIGHT_SUB; }
// Text inside an output box (the box is the opposite colour to the face).
inline NVGcolor boxInk(Look l) { return l == DARK ? BRIGHT_INK : DARK_INK; }

static const char* FONT_TITLE = "res/fonts/space-grotesk-latin-700-normal.ttf";
static const char* FONT_MONO = "res/fonts/jetbrains-mono-latin-500-normal.ttf";

inline std::shared_ptr<window::Font> titleFont() { return APP->window->loadFont(asset::plugin(pluginInstance, FONT_TITLE)); }
inline std::shared_ptr<window::Font> monoFont() { return APP->window->loadFont(asset::plugin(pluginInstance, FONT_MONO)); }

inline void text(NVGcontext* vg, std::shared_ptr<window::Font> font, float xmm, float ymm, float sizeMm,
	const char* s, NVGcolor color, int align = NVG_ALIGN_CENTER, float spacing = 0.f) {
	nvgFontFaceId(vg, font->handle);
	nvgFontSize(vg, mm2px(sizeMm));
	nvgTextLetterSpacing(vg, spacing);
	nvgFillColor(vg, color);
	nvgTextAlign(vg, align | NVG_ALIGN_MIDDLE);
	nvgText(vg, mm2px(xmm), mm2px(ymm), s, nullptr);
}

// The family header: the name centred, the what-it-is line under it.
inline void header(NVGcontext* vg, std::shared_ptr<window::Font> font, Look l, float widthMm, const char* name, const char* what) {
	text(vg, font, widthMm / 2, 11.6f, 6.2f, name, ink(l));
	text(vg, font, widthMm / 2, 16.6f, 2.3f, what, sub(l));
}

// A knob in two layers: a still body (bg) and a turning part (fg).
struct Knob : app::SvgKnob {
	widget::SvgWidget* bg;
	Knob(const std::string& bgFile, const std::string& fgFile) {
		minAngle = -0.83f * M_PI;
		maxAngle = 0.83f * M_PI;
		bg = new widget::SvgWidget;
		fb->addChildBelow(bg, tw);
		setSvg(Svg::load(asset::plugin(pluginInstance, fgFile)));
		bg->setSvg(Svg::load(asset::plugin(pluginInstance, bgFile)));
		shadow->opacity = 0.45f;
		shadow->blurRadius = 2.f;
		shadow->box.pos = Vec(box.size.x * 0.04f, box.size.y * 0.1f);
	}
};
// Dark look, knob "Soft". tag = diameter in tenths of a mm, as scripts/kit.py names the files.
inline std::string darkBg(const char* tag) { return std::string("res/kit/knob-dark-") + tag + "-bg.svg"; }
inline std::string darkFg(const char* tag) { return std::string("res/kit/knob-dark-") + tag + "-fg.svg"; }
// Bright look, knob "Skirt" with a colour cap; lightLine for dark caps.
inline std::string brightBg(const char* tag, const char* cap) { return std::string("res/kit/knob-bright-") + tag + "-" + cap + "-bg.svg"; }
inline std::string brightFg(const char* tag, bool lightLine = false) {
	return std::string("res/kit/knob-bright-") + tag + (lightLine ? "-fg-light.svg" : "-fg.svg");
}

struct Jack : app::SvgPort {
	Jack() {
		setSvg(Svg::load(asset::plugin(pluginInstance, "res/kit/jack.svg")));
		shadow->opacity = 0.35f;
	}
};

} // namespace kit
