#include "LoboLook.h"
#include <BinaryData.h>

namespace look
{
    Faces::Faces()
        : face { juce::Typeface::createSystemTypefaceFor(BinaryData::InterRegular_ttf,  size_t(BinaryData::InterRegular_ttfSize)),
                 juce::Typeface::createSystemTypefaceFor(BinaryData::InterMedium_ttf,   size_t(BinaryData::InterMedium_ttfSize)),
                 juce::Typeface::createSystemTypefaceFor(BinaryData::InterSemiBold_ttf, size_t(BinaryData::InterSemiBold_ttfSize)) }
    {
    }

    juce::Font font(float pixels, Weight weight)
    {
        juce::SharedResourcePointer<Faces> faces; // la ventana guarda una referencia (ver Faces): no se vuelve a cargar
        return juce::Font(juce::FontOptions(faces->face[size_t(weight)]).withPointHeight(pixels));
    }

    void panel(juce::Graphics& g, juce::Rectangle<float> r, float corner)
    {
        juce::DropShadow(juce::Colours::black.withAlpha(0.45f), 18, { 0, 5 }).drawForRectangle(g, r.toNearestInt());
        g.setGradientFill(juce::ColourGradient(juce::Colour(0xf7282630), 0, r.getY(), juce::Colour(0xf719171e), 0, r.getBottom(), false));
        g.fillRoundedRectangle(r, corner);
        g.setColour(juce::Colours::white.withAlpha(0.085f));
        g.drawRoundedRectangle(r.reduced(0.5f), corner, 1.0f);
    }

    static juce::PathStrokeType stroke(float w) { return { w, juce::PathStrokeType::curved, juce::PathStrokeType::rounded }; }
}

namespace icons
{
    using look::stroke;

    void shape(juce::Graphics& g, int type, juce::Rectangle<float> r, juce::Colour c, float thick)
    {
        juce::Path p;
        const float x = r.getX(), w = r.getWidth(), top = r.getY(), bot = r.getBottom(), mid = r.getCentreY();
        auto at = [&](float u) { return x + w * u; };
        switch (type)
        {
            case 1: p.startNewSubPath(at(0), top); p.lineTo(at(0.25f), top); p.cubicTo(at(0.5f), top, at(0.45f), bot, at(0.7f), bot); p.lineTo(at(1), bot); break;
            case 2: p.startNewSubPath(at(0), bot); p.lineTo(at(0.3f), bot); p.cubicTo(at(0.55f), bot, at(0.5f), top, at(0.75f), top); p.lineTo(at(1), top); break;
            case 3: p.startNewSubPath(at(0.05f), bot); p.cubicTo(at(0.2f), top, at(0.35f), top, at(0.55f), top); p.lineTo(at(1), top); break;
            case 4: p.startNewSubPath(at(0), top); p.lineTo(at(0.45f), top); p.cubicTo(at(0.65f), top, at(0.8f), top, at(0.95f), bot); break;
            case 5: p.startNewSubPath(at(0), top); p.lineTo(at(0.3f), top); p.lineTo(at(0.5f), bot); p.lineTo(at(0.7f), top); p.lineTo(at(1), top); break;
            case 6: p.startNewSubPath(at(0), bot); p.cubicTo(at(0.3f), bot, at(0.3f), top, at(0.5f), top); p.cubicTo(at(0.7f), top, at(0.7f), bot, at(1), bot); break;
            case 7: p.startNewSubPath(at(0), bot); p.lineTo(at(1), top); break;
            case 8: p.startNewSubPath(at(0), mid); p.lineTo(at(1), mid); p.addEllipse(at(0.5f) - 2.5f, mid - 2.5f, 5.0f, 5.0f); break;
            default: p.startNewSubPath(at(0), bot); p.lineTo(at(0.15f), bot); p.cubicTo(at(0.4f), bot, at(0.35f), top, at(0.5f), top);
                     p.cubicTo(at(0.65f), top, at(0.6f), bot, at(0.85f), bot); p.lineTo(at(1), bot); break;
        }
        g.setColour(c);
        g.strokePath(p, stroke(thick));
    }

    void power(juce::Graphics& g, juce::Rectangle<float> r, juce::Colour c)
    {
        const auto m = r.getCentre();
        const float rad = juce::jmin(r.getWidth(), r.getHeight()) * 0.5f;
        juce::Path p;
        p.addCentredArc(m.x, m.y, rad, rad, 0.0f, 0.65f, juce::MathConstants<float>::twoPi - 0.65f, true);
        p.startNewSubPath(m.x, m.y - rad - 0.5f);
        p.lineTo(m.x, m.y - rad * 0.1f);
        g.setColour(c);
        g.strokePath(p, stroke(1.5f));
    }

    void phones(juce::Graphics& g, juce::Rectangle<float> r, juce::Colour c)
    {
        juce::Path band;
        const float w = r.getWidth(), y = r.getY() + r.getHeight() * 0.58f;
        band.addCentredArc(r.getCentreX(), y, w * 0.42f, r.getHeight() * 0.5f, 0.0f, -juce::MathConstants<float>::halfPi, juce::MathConstants<float>::halfPi, true);
        g.setColour(c);
        g.strokePath(band, juce::PathStrokeType(1.4f));
        g.fillRoundedRectangle(r.getX(), y - 1.0f, w * 0.26f, r.getHeight() * 0.42f, 1.5f);
        g.fillRoundedRectangle(r.getRight() - w * 0.26f, y - 1.0f, w * 0.26f, r.getHeight() * 0.42f, 1.5f);
    }

    void cross(juce::Graphics& g, juce::Rectangle<float> r, juce::Colour c)
    {
        juce::Path p;
        p.startNewSubPath(r.getTopLeft());  p.lineTo(r.getBottomRight());
        p.startNewSubPath(r.getTopRight()); p.lineTo(r.getBottomLeft());
        g.setColour(c);
        g.strokePath(p, stroke(1.4f));
    }

    void arrow(juce::Graphics& g, juce::Point<float> c, int dir, juce::Colour col)
    {
        juce::Path a;
        if (dir == 0) { a.startNewSubPath(c.x - 3.2f, c.y - 1.6f); a.lineTo(c.x, c.y + 1.6f); a.lineTo(c.x + 3.2f, c.y - 1.6f); }
        else { const float k = 1.9f * float(dir); a.startNewSubPath(c.x - k, c.y - 3.8f); a.lineTo(c.x + k, c.y); a.lineTo(c.x - k, c.y + 3.8f); }
        g.setColour(col);
        g.strokePath(a, stroke(1.4f));
    }

    void turn(juce::Graphics& g, juce::Rectangle<float> r, bool back, juce::Colour c)
    {
        juce::Path p; // en un cuadro de 14 x 11
        p.startNewSubPath(4.2f, 0.6f); p.lineTo(1.0f, 3.8f); p.lineTo(4.2f, 7.0f);
        p.startNewSubPath(1.2f, 3.8f); p.lineTo(8.8f, 3.8f);
        p.cubicTo(14.0f, 3.8f, 14.0f, 10.4f, 8.8f, 10.4f); p.lineTo(6.4f, 10.4f);
        if (!back) p.applyTransform(juce::AffineTransform::scale(-1.0f, 1.0f).translated(14.0f, 0.0f));
        p.applyTransform(juce::AffineTransform::scale(r.getWidth() / 14.0f, r.getHeight() / 11.0f).translated(r.getX(), r.getY()));
        g.setColour(c);
        g.strokePath(p, stroke(1.4f));
    }

    void pencil(juce::Graphics& g, juce::Rectangle<float> r, juce::Colour c)
    {
        const float s = r.getWidth() / 12.0f;
        juce::Path p;
        p.startNewSubPath(1.0f, 11.0f); p.lineTo(1.9f, 7.9f); p.lineTo(8.9f, 0.9f); p.lineTo(11.1f, 3.1f); p.lineTo(4.1f, 10.1f); p.closeSubPath();
        p.startNewSubPath(7.3f, 2.5f); p.lineTo(9.5f, 4.7f);
        p.applyTransform(juce::AffineTransform::scale(s).translated(r.getX(), r.getY()));
        g.setColour(c);
        g.strokePath(p, stroke(1.2f));
    }

    void corners(juce::Graphics& g, juce::Rectangle<float> r, bool inwards, juce::Colour c)
    {
        juce::Path p;
        const float k = r.getWidth() * 0.34f;
        for (int i = 0; i < 4; ++i)
        {
            const bool rightSide = i % 2 == 1, low = i > 1;
            const float x = rightSide ? r.getRight() : r.getX(), y = low ? r.getBottom() : r.getY();
            const float dx = rightSide ? -k : k, dy = low ? -k : k;
            if (inwards) { p.startNewSubPath(x, y + dy); p.lineTo(x + dx, y + dy); p.lineTo(x + dx, y); }
            else         { p.startNewSubPath(x, y + dy); p.lineTo(x, y); p.lineTo(x + dx, y); }
        }
        g.setColour(c);
        g.strokePath(p, stroke(1.3f));
    }

    juce::Path wolf()
    {
        juce::Path p;
        p.startNewSubPath(16, 12); p.lineTo(22, 22); p.lineTo(26, 17);
        p.lineTo(30, 22); p.lineTo(36, 12); p.lineTo(33, 30);
        p.lineTo(26, 35); p.lineTo(19, 30); p.closeSubPath();
        return p;
    }
}

LoboLookAndFeel::LoboLookAndFeel()
{
    setColour(juce::PopupMenu::backgroundColourId, look::menu);
    setColour(juce::TextEditor::highlightColourId, look::gold.withAlpha(0.30f));
    setColour(juce::CaretComponent::caretColourId, look::gold);
    setColour(juce::Slider::textBoxHighlightColourId, look::gold.withAlpha(0.30f));
    setColour(juce::ComboBox::textColourId, look::text);
}

static juce::String prop(const juce::Component& c, const char* name) { return c.getProperties()[name].toString(); }
static juce::Colour tintOf(const juce::Component& c, juce::Colour normal)
{
    return c.getProperties().contains("tint") ? juce::Colour(juce::uint32(juce::int64(c.getProperties()["tint"]))) : normal;
}

// ----- perillas y barras
void LoboLookAndFeel::drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height, float sliderPos, float startAngle, float endAngle, juce::Slider& slider)
{
    const auto bounds = juce::Rectangle<float>(float(x), float(y), float(width), float(height)).reduced(3.0f);
    const float radius = juce::jmin(bounds.getWidth(), bounds.getHeight()) * 0.5f;
    const auto c = bounds.getCentre();
    const bool live = slider.isEnabled(), over = live && slider.isMouseOverOrDragging(true);
    const float angle = startAngle + sliderPos * (endAngle - startAngle);
    const auto accent = slider.findColour(juce::Slider::rotarySliderFillColourId).withMultipliedAlpha(live ? 1.0f : 0.25f);
    const float body = radius - 5.5f;

    juce::DropShadow(juce::Colours::black.withAlpha(0.45f), 7, { 0, 3 })
        .drawForRectangle(g, juce::Rectangle<float>(c.x - body * 0.7f, c.y - body * 0.7f, body * 1.4f, body * 1.4f).toNearestInt());
    g.setGradientFill(juce::ColourGradient(juce::Colour(over ? 0xff3a3944 : 0xff32313b), c.x, c.y - body, juce::Colour(0xff1d1c23), c.x, c.y + body, false));
    g.fillEllipse(c.x - body, c.y - body, body * 2.0f, body * 2.0f);
    g.setGradientFill(juce::ColourGradient(juce::Colours::white.withAlpha(0.20f), c.x, c.y - body, juce::Colours::white.withAlpha(0.03f), c.x, c.y + body, false));
    g.drawEllipse(c.x - body + 0.5f, c.y - body + 0.5f, body * 2.0f - 1.0f, body * 2.0f - 1.0f, 1.0f);

    const float arcR = radius - 1.5f;
    juce::Path back;
    back.addCentredArc(c.x, c.y, arcR, arcR, 0.0f, startAngle, endAngle, true);
    g.setColour(juce::Colours::black.withAlpha(0.42f));
    g.strokePath(back, look::stroke(2.2f));

    const float from = slider.getMinimum() < 0.0 ? startAngle + float(slider.valueToProportionOfLength(0.0)) * (endAngle - startAngle) : startAngle; // con signo, el arco sale desde 0
    if (std::abs(angle - from) > 0.01f)
    {
        juce::Path val;
        val.addCentredArc(c.x, c.y, arcR, arcR, 0.0f, juce::jmin(from, angle), juce::jmax(from, angle), true);
        g.setColour(accent.withMultipliedAlpha(0.13f));
        g.strokePath(val, look::stroke(5.5f));
        g.setColour(accent);
        g.strokePath(val, look::stroke(2.2f));
    }
    const juce::Point<float> dir(std::sin(angle), -std::cos(angle));
    g.setColour(juce::Colours::white.withAlpha(live ? 0.88f : 0.25f));
    juce::Path needle;
    needle.startNewSubPath(c + dir * (body * 0.60f));
    needle.lineTo(c + dir * (body * 0.84f));
    g.strokePath(needle, look::stroke(1.7f));
}

void LoboLookAndFeel::drawLinearSlider(juce::Graphics& g, int x, int y, int width, int height, float pos, float low, float high, juce::Slider::SliderStyle style, juce::Slider& slider)
{
    const float left = float(x), w = float(width), alpha = slider.isEnabled() ? 1.0f : 0.4f;
    const auto accent = slider.findColour(juce::Slider::thumbColourId).withMultipliedAlpha(alpha);
    const bool over = slider.isEnabled() && slider.isMouseOverOrDragging(true);
    if (style == juce::Slider::LinearBar) // solo una linea fina bajo el texto
    {
        const float base = float(y + height) - 2.5f;
        if (over)
        {
            g.setColour(juce::Colours::white.withAlpha(0.055f));
            g.fillRoundedRectangle(slider.getLocalBounds().toFloat(), 5.0f);
        }
        g.setColour(juce::Colours::white.withAlpha(0.10f));
        g.fillRoundedRectangle(left + 6.0f, base, w - 12.0f, 1.5f, 0.75f);
        g.setColour(accent.withMultipliedAlpha(0.9f));
        g.fillRoundedRectangle(left + 6.0f, base, juce::jmax(0.0f, (pos - left) / w) * (w - 12.0f), 1.5f, 0.75f);
        return;
    }
    const float cy = float(y) + float(height) * 0.5f;
    const bool two = style == juce::Slider::TwoValueHorizontal;
    const float a = two ? low : left, b = two ? high : pos;
    g.setColour(juce::Colours::black.withAlpha(0.45f));
    g.fillRoundedRectangle(left, cy - 1.25f, w, 2.5f, 1.25f);
    g.setColour(accent.withMultipliedAlpha(0.75f));
    g.fillRoundedRectangle(a, cy - 1.25f, juce::jmax(0.0f, b - a), 2.5f, 1.25f);
    auto knob = [&](float at)
    {
        g.setColour(juce::Colours::black.withAlpha(0.35f));
        g.fillEllipse(at - 5.0f, cy - 4.0f, 10.0f, 10.0f);
        const float r = over ? 5.0f : 4.5f;
        g.setColour(accent.interpolatedWith(juce::Colours::white, 0.35f).withMultipliedAlpha(alpha));
        g.fillEllipse(at - r, cy - r, r * 2.0f, r * 2.0f);
    };
    if (two) { knob(low); knob(high); }
    else     knob(pos);
}

juce::Label* LoboLookAndFeel::createSliderTextBox(juce::Slider& slider)
{
    auto* l = LookAndFeel_V4::createSliderTextBox(slider);
    l->setFont(look::font(slider.getSliderStyle() == juce::Slider::LinearBar ? 11.5f : 11.0f));
    l->setMinimumHorizontalScale(0.9f);
    return l;
}

// ----- botones
void LoboLookAndFeel::drawButtonBackground(juce::Graphics& g, juce::Button& b, const juce::Colour&, bool over, bool down)
{
    const auto r = b.getLocalBounds().toFloat().reduced(0.5f);
    const bool on = b.getToggleState(), live = b.isEnabled();
    if (b.getProperties().contains("icon") || b.getProperties().contains("flat")) // en las barras no hay cajas: solo se iluminan al pasar
    {
        if (on)
        {
            g.setColour(tintOf(b, look::gold).withAlpha(0.13f));
            g.fillRoundedRectangle(r, 5.0f);
        }
        else if (over && live)
        {
            g.setColour(juce::Colours::white.withAlpha(down ? 0.11f : 0.065f));
            g.fillRoundedRectangle(r, 5.0f);
        }
        return;
    }
    const auto tint = tintOf(b, look::blue);
    g.setColour(on ? tint.withAlpha(over ? 0.34f : 0.26f) : juce::Colours::white.withAlpha(live ? (down ? 0.13f : over ? 0.10f : 0.05f) : 0.025f));
    g.fillRoundedRectangle(r, 4.0f);
    g.setColour(on ? tint.withAlpha(0.60f) : juce::Colours::white.withAlpha(live ? 0.08f : 0.04f));
    g.drawRoundedRectangle(r, 4.0f, 1.0f);
}

void LoboLookAndFeel::drawButtonText(juce::Graphics& g, juce::TextButton& b, bool over, bool)
{
    const auto icon = prop(b, "icon");
    const auto r = b.getLocalBounds().toFloat();
    const bool on = b.getToggleState(), live = b.isEnabled();
    const auto tint = tintOf(b, look::gold);
    const auto ink = !live ? look::faint.withAlpha(0.55f) : on ? tint : look::text.withAlpha(over ? 1.0f : 0.80f);

    if (icon == "phones") { icons::phones(g, r.withSizeKeepingCentre(13.0f, 11.0f), b.findColour(juce::TextButton::buttonColourId) == juce::Colour(0xff38bdf8) ? look::blue : ink); return; }
    if (icon == "cross")  { icons::cross(g, r.withSizeKeepingCentre(7.0f, 7.0f), over ? look::red : ink); return; }
    if (icon == "prev" || icon == "next") { icons::arrow(g, r.getCentre(), icon == "prev" ? -1 : 1, ink); return; }
    if (icon == "undo" || icon == "redo") { icons::turn(g, r.withSizeKeepingCentre(13.0f, 10.0f), icon == "undo", ink); return; }
    if (icon == "full")   { icons::corners(g, r.withSizeKeepingCentre(10.0f, 10.0f), prop(b, "state") == "in", ink); return; }

    if (const auto side = prop(b, "ab"); side.isNotEmpty()) // la version que suena se ve encendida
    {
        g.setFont(look::font(12.0f, look::medium));
        const float mid = r.getCentreX();
        auto letter = [&](const char* t, float x, juce::Colour c) { g.setColour(c); g.drawText(t, juce::Rectangle<float>(x - 8.0f, 0.0f, 16.0f, r.getHeight()), juce::Justification::centred, false); };
        letter("A", mid - 8.0f, side == "A" ? look::text : look::faint);
        letter("/", mid, look::faint);
        letter("B", mid + 8.0f, side == "B" ? look::text : look::faint);
        return;
    }
    const bool flat = b.getProperties().contains("flat");
    auto area = r;
    if (icon == "pencil")
    {
        icons::pencil(g, { r.getX() + 8.0f, r.getCentreY() - 5.0f, 10.0f, 10.0f }, ink);
        area = r.withTrimmedLeft(20.0f);
    }
    g.setFont(flat ? look::font(12.0f) : look::font(10.5f, look::medium));
    g.setColour(flat ? ink : (on ? juce::Colours::white : look::text.withAlpha(live ? (over ? 1.0f : 0.78f) : 0.30f)));
    g.drawText(b.getButtonText(), area, juce::Justification::centred, false);
}

void LoboLookAndFeel::drawToggleButton(juce::Graphics& g, juce::ToggleButton& b, bool over, bool)
{
    const auto r = b.getLocalBounds().toFloat();
    const bool on = b.getToggleState(), live = b.isEnabled();
    if (prop(b, "icon") == "power")
    {
        if (over)
        {
            g.setColour(juce::Colours::white.withAlpha(0.065f));
            g.fillRoundedRectangle(r, 5.0f);
        }
        icons::power(g, r.withSizeKeepingCentre(11.0f, 11.0f), on ? look::faint : look::gold);
        return;
    }
    const auto tint = tintOf(b, look::gold);
    const auto ink = look::text.withAlpha(!live ? 0.28f : on ? 0.95f : over ? 0.80f : 0.55f);
    if (b.getProperties().contains("chip")) // pastilla con una luz
    {
        const auto box = r.reduced(0.5f);
        g.setColour(juce::Colours::white.withAlpha(on ? 0.075f : over ? 0.055f : 0.03f));
        g.fillRoundedRectangle(box, 5.0f);
        g.setColour(juce::Colours::white.withAlpha(0.06f));
        g.drawRoundedRectangle(box, 5.0f, 1.0f);
        const juce::Point<float> dot(r.getX() + 12.0f, r.getCentreY());
        if (on)
        {
            g.setColour(tint.withAlpha(0.22f));
            g.fillEllipse(dot.x - 5.0f, dot.y - 5.0f, 10.0f, 10.0f);
        }
        g.setColour(on ? tint : juce::Colours::white.withAlpha(0.16f));
        g.fillEllipse(dot.x - 2.5f, dot.y - 2.5f, 5.0f, 5.0f);
        g.setFont(look::font(11.0f));
        g.setColour(ink);
        g.drawText(b.getButtonText(), r.withTrimmedLeft(19.0f).withTrimmedRight(5.0f), juce::Justification::centred, false);
        return;
    }
    const juce::Rectangle<float> box(r.getX() + 4.0f, r.getCentreY() - 5.5f, 11.0f, 11.0f);
    g.setColour(on ? tint.withAlpha(live ? 0.95f : 0.3f) : juce::Colours::black.withAlpha(0.30f));
    g.fillRoundedRectangle(box, 3.0f);
    if (on)
    {
        juce::Path tick;
        tick.startNewSubPath(box.getX() + 2.9f, box.getCentreY() + 0.2f);
        tick.lineTo(box.getX() + 4.8f, box.getBottom() - 3.4f);
        tick.lineTo(box.getRight() - 2.7f, box.getY() + 3.5f);
        g.setColour(juce::Colour(0xff17151b));
        g.strokePath(tick, look::stroke(1.5f));
    }
    else
    {
        g.setColour(juce::Colours::white.withAlpha(live ? (over ? 0.42f : 0.26f) : 0.12f));
        g.drawRoundedRectangle(box.reduced(0.5f), 2.6f, 1.0f);
    }
    g.setFont(look::font(11.0f));
    g.setColour(ink);
    g.drawText(b.getButtonText(), r.withTrimmedLeft(20.0f), juce::Justification::centredLeft, false);
}

// ----- listas
void LoboLookAndFeel::drawComboBox(juce::Graphics& g, int w, int h, bool, int, int, int, int, juce::ComboBox& box)
{
    const auto r = juce::Rectangle<float>(0, 0, float(w), float(h)).reduced(0.5f);
    const auto kind = prop(box, "look");
    const bool over = box.isMouseOver(true) && box.isEnabled();
    const auto ink = look::text.withAlpha(over ? 1.0f : 0.78f);

    if (kind == "title" || kind == "foot" || kind == "row") // sin caja: texto, y una sombra al pasar
    {
        if (over)
        {
            g.setColour(juce::Colours::white.withAlpha(0.065f));
            g.fillRoundedRectangle(r, 5.0f);
        }
        if (kind != "title") icons::arrow(g, { float(w) - 10.0f, float(h) * 0.5f + 0.5f }, 0, kind == "foot" || over ? look::soft : look::faint);
        return;
    }

    const auto tint = tintOf(box, look::soft);
    if (kind != "plain" || over)
    {
        g.setColour(juce::Colours::white.withAlpha(over ? 0.085f : 0.045f));
        g.fillRoundedRectangle(r, 6.0f);
        g.setColour(tint.withAlpha(kind == "plain" ? 0.14f : 0.26f));
        g.drawRoundedRectangle(r, 6.0f, 1.0f);
    }
    if (kind == "type")
        icons::shape(g, juce::jmax(0, box.getSelectedItemIndex()), { 10.0f, float(h) * 0.5f - 4.0f, 16.0f, 8.0f }, tint.interpolatedWith(juce::Colours::white, 0.45f));
    if (kind == "place") // dos circulos: se encienden segun los canales que toca
    {
        const int at = juce::jmax(0, box.getSelectedItemIndex());
        const float cy = float(h) * 0.5f;
        const bool l = at == 0 || at == 3 || at == 2, rr = at == 0 || at == 4 || at == 2;
        g.setColour(ink.withMultipliedAlpha(at == 1 ? 0.35f : (l ? 1.0f : 0.3f)));
        g.drawEllipse(8.5f, cy - 4.0f, 8.0f, 8.0f, 1.2f);
        g.setColour(ink.withMultipliedAlpha(at == 1 ? 0.35f : (rr ? 1.0f : 0.3f)));
        g.drawEllipse(12.5f, cy - 4.0f, 8.0f, 8.0f, 1.2f);
        if (at == 1) { g.setColour(ink); g.fillEllipse(12.5f, cy - 2.2f, 4.0f, 4.4f); }
    }
}

void LoboLookAndFeel::positionComboBoxText(juce::ComboBox& box, juce::Label& label)
{
    const auto kind = prop(box, "look");
    int left = 4, right = 4;
    auto just = juce::Justification::centred;
    float size = 11.5f;
    if (kind == "title")      size = 12.5f;
    else if (kind == "foot")  { left = 6; right = 18; just = juce::Justification::centredLeft; }
    else if (kind == "row")   { left = 4; right = 21; just = juce::Justification::centredRight; }
    else if (kind == "type")  { left = 31; just = juce::Justification::centredLeft; size = 12.0f; }
    else if (kind == "place") { left = 27; just = juce::Justification::centredLeft; size = 11.0f; }
    label.setBounds(left, 0, box.getWidth() - left - right, box.getHeight());
    label.setBorderSize({});
    label.setJustificationType(just);
    label.setFont(look::font(size));
    label.setMinimumHorizontalScale(0.85f);
}

void LoboLookAndFeel::drawPopupMenuBackground(juce::Graphics& g, int w, int h)
{
    g.fillAll(look::menu);
    g.setColour(juce::Colours::white.withAlpha(0.09f));
    g.drawRect(0, 0, w, h);
}

void LoboLookAndFeel::getIdealPopupMenuItemSize(const juce::String& t, bool separator, int, int& width, int& height)
{
    if (separator) { width = 50; height = 9; return; }
    height = 24;
    width = juce::roundToInt(juce::GlyphArrangement::getStringWidth(getPopupMenuFont(), t)) + 48;
}

void LoboLookAndFeel::drawPopupMenuItem(juce::Graphics& g, const juce::Rectangle<int>& area, bool separator, bool active, bool highlighted, bool ticked, bool,
                                        const juce::String& t, const juce::String&, const juce::Drawable*, const juce::Colour*)
{
    const auto r = area.toFloat();
    if (separator)
    {
        g.setColour(juce::Colours::white.withAlpha(0.08f));
        g.fillRect(r.getX() + 10.0f, r.getCentreY() - 0.5f, r.getWidth() - 20.0f, 1.0f);
        return;
    }
    if (highlighted && active)
    {
        g.setColour(juce::Colours::white.withAlpha(0.075f));
        g.fillRoundedRectangle(r.reduced(4.0f, 1.0f), 4.0f);
    }
    if (ticked)
    {
        g.setColour(look::gold);
        g.fillEllipse(r.getX() + 11.5f, r.getCentreY() - 2.5f, 5.0f, 5.0f);
    }
    g.setFont(getPopupMenuFont());
    g.setColour(active ? (ticked ? look::text : look::text.withAlpha(highlighted ? 1.0f : 0.78f)) : look::faint.withAlpha(0.6f));
    g.drawText(t, r.withTrimmedLeft(25.0f).withTrimmedRight(10.0f), juce::Justification::centredLeft, true);
}

void LoboLookAndFeel::drawPopupMenuSectionHeader(juce::Graphics& g, const juce::Rectangle<int>& area, const juce::String& t)
{
    g.setFont(look::font(10.0f, look::medium));
    g.setColour(look::faint.brighter(0.2f));
    g.drawText(t, area.toFloat().withTrimmedLeft(12.0f), juce::Justification::centredLeft, true);
}

void LoboLookAndFeel::drawCornerResizer(juce::Graphics& g, int w, int h, bool over, bool dragging)
{
    g.setColour(juce::Colours::white.withAlpha(over || dragging ? 0.50f : 0.20f));
    for (float k : { 4.0f, 7.5f, 11.0f })
        g.drawLine(float(w) - k - 2.0f, float(h) - 2.0f, float(w) - 2.0f, float(h) - k - 2.0f, 1.0f);
}
