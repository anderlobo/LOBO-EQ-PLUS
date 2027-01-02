#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

// Aspecto de LOBO EQ+: letra, colores, iconos y controles en un solo sitio
namespace look
{
    const juce::Colour gold     { 0xfff2c14e };
    const juce::Colour blue     { 0xff5cc3f2 };
    const juce::Colour violet   { 0xffb07cf7 };
    const juce::Colour red      { 0xffef5b5b };
    const juce::Colour text     { 0xffe4e4ea };
    const juce::Colour soft     { 0xffa2a2ae };
    const juce::Colour faint    { 0xff6e6e7a };
    const juce::Colour barTop   { 0xff211f26 };
    const juce::Colour barLow   { 0xff19171d };
    const juce::Colour menu     { 0xff1d1b22 };

    enum Weight { regular = 0, medium = 1, semibold = 2 };
    // las tres letras, cargadas una sola vez: cada ventana tiene que guardar un SharedResourcePointer<Faces>
    struct Faces { Faces(); std::array<juce::Typeface::Ptr, 3> face; };
    juce::Font font(float pixels, Weight = regular); // Inter, incluida en el plugin: se ve igual en cualquier computadora

    void panel(juce::Graphics&, juce::Rectangle<float>, float corner); // ventanitas flotantes
}

namespace icons
{
    void shape(juce::Graphics&, int type, juce::Rectangle<float>, juce::Colour, float thick = 1.5f); // forma del filtro en pequeno
    void power(juce::Graphics&, juce::Rectangle<float>, juce::Colour);
    void phones(juce::Graphics&, juce::Rectangle<float>, juce::Colour);
    void cross(juce::Graphics&, juce::Rectangle<float>, juce::Colour);
    void arrow(juce::Graphics&, juce::Point<float> centre, int dir, juce::Colour); // 0 abajo, -1 izquierda, 1 derecha
    void turn(juce::Graphics&, juce::Rectangle<float>, bool back, juce::Colour);   // deshacer y rehacer
    void pencil(juce::Graphics&, juce::Rectangle<float>, juce::Colour);
    void corners(juce::Graphics&, juce::Rectangle<float>, bool inwards, juce::Colour); // pantalla completa
    juce::Path wolf();
}

class LoboLookAndFeel : public juce::LookAndFeel_V4
{
public:
    LoboLookAndFeel();
    void drawRotarySlider(juce::Graphics&, int x, int y, int width, int height, float sliderPos, float startAngle, float endAngle, juce::Slider&) override;
    void drawLinearSlider(juce::Graphics&, int x, int y, int width, int height, float pos, float low, float high, juce::Slider::SliderStyle, juce::Slider&) override;
    int getSliderThumbRadius(juce::Slider&) override { return 6; }
    juce::Label* createSliderTextBox(juce::Slider&) override;
    void drawButtonBackground(juce::Graphics&, juce::Button&, const juce::Colour&, bool over, bool down) override;
    void drawButtonText(juce::Graphics&, juce::TextButton&, bool over, bool down) override;
    void drawToggleButton(juce::Graphics&, juce::ToggleButton&, bool over, bool down) override;
    void drawComboBox(juce::Graphics&, int w, int h, bool down, int bx, int by, int bw, int bh, juce::ComboBox&) override;
    void positionComboBoxText(juce::ComboBox&, juce::Label&) override;
    void drawPopupMenuBackground(juce::Graphics&, int w, int h) override;
    void drawPopupMenuItem(juce::Graphics&, const juce::Rectangle<int>&, bool separator, bool active, bool highlighted, bool ticked, bool subMenu,
                           const juce::String& text, const juce::String& shortcut, const juce::Drawable*, const juce::Colour*) override;
    void drawPopupMenuSectionHeader(juce::Graphics&, const juce::Rectangle<int>&, const juce::String&) override;
    void getIdealPopupMenuItemSize(const juce::String&, bool separator, int standardHeight, int& width, int& height) override;
    void drawCornerResizer(juce::Graphics&, int w, int h, bool over, bool dragging) override;
    juce::Font getTextButtonFont(juce::TextButton&, int) override { return look::font(11.0f, look::medium); }
    juce::Font getComboBoxFont(juce::ComboBox&) override          { return look::font(11.5f); }
    juce::Font getPopupMenuFont() override                        { return look::font(11.5f); }
};
