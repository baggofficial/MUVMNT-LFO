#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include "PluginProcessor.h"
#include "PaperLookAndFeel.h"
#include "EnvelopeEditor.h"
#include "LevelMeter.h"
#include "MultibandPanel.h"
#include "PresetMenu.h"
#include "TriggerPanel.h"
#include "AlignPanel.h"
#include "KickFxPanel.h"

class FreeLfoEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit FreeLfoEditor(FreeLfoProcessor&);
    ~FreeLfoEditor() override;
    void paint(juce::Graphics&) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress&) override;
    void setDarkMode(bool dark, bool persist = true); // light / dark theme; persist = remember it for next time
    void selectBandForSnapshot(int band) { mbPanel.selectBand(band); }
    void curveFromKick(kickfit::Style); // the Safe / Precise buttons: a starting curve for the curve on screen
    juce::String currentNote() const { return shownMb ? mbPanel.currentNote() : curve.currentNote(); }
    // 60 or 30 animation steps a second. persist = remember it, for every instance opened from now on.
    void setFrameRate(int framesPerSecond, bool persist = true);
    int frameRate() const { return thirtyFps ? 30 : 60; }
    double animationStepMs() const { return thirtyFps ? 30.0 : 13.0; } // the shortest time between two steps (see the clock below)
    // One step of everything that moves in the window. Normally driven by the display; public for the screenless tests.
    void animate()
    {
        kickSafeBtn.animate();    // the fading glow after a press (idle: one comparison)
        kickPreciseBtn.animate();
        kickMaxBtn.animate();
        triggerBtn.animate(proc);
        if (shownMb) { mbPanel.animate(thirtyFps ? 1 : 2); return; }
        curve.animate();
        curveMeter.animate();
        inMeter.animate();
        outMeter.animate();
    }

private:
    FreeLfoProcessor& proc;
    PaperLookAndFeel laf;
    EnvelopeEditor curve;
    WrapMeter curveMeter { proc, curve };
    LevelMeter inMeter { proc, false, "IN", LevelMeter::fullBandTopDb }, outMeter { proc, true, "OUT", LevelMeter::fullBandTopDb };
    MultibandPanel mbPanel;

    SyncSwitch mode;               // beside the Rate knob
    Knob rate, depth, smooth, offset, wave;
    juce::ToggleButton retrigger { "MIDI retrigger" };
    SnapButton snap;
    BezierToggle bezier;
    PresetButton presetBtn;
    TriggerKey triggerBtn { "Trigger", 3.5f, true };   // among the curve tools: opens the sidechain trigger panel
    std::unique_ptr<juce::Component> triggerPopup;
    TriggerKey alignBtn { "Align", 3.5f, true };       // opens the Align panel: delay against the kick
    std::unique_ptr<juce::Component> alignPopup;
    TriggerKey fxBtn { "Kick FX", 3.5f, true };        // opens the Kick FX panel: spectral duck and ring mod
    std::unique_ptr<juce::Component> fxPopup;
    std::unique_ptr<juce::Component> presetPopup; // the open preset popup (a layer inside this window), if any
    juce::TooltipWindow tooltipWindow { this, 500 }; // the icon buttons explain themselves on hover
    juce::TextButton reset { "Reset curve" };
    ModeSwitchButton modeSwitch;   // Single <-> Multiband
    TrimKnob inTrim, outTrim;      // input / output gain, right under the meters
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> inTrimA, outTrimA;
    PolarityButton polarityBtn;    // under the trims, in both tabs
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> polarityA;
    ClipButton clipBtn;            // multiband only, under that
    std::unique_ptr<juce::ParameterAttachment> clipA;
    BypassButton bypassBtn;        // top right, beside Reset
    juce::TextButton dotBtn { juce::String::fromUTF8("\xE2\x80\xA2") }, tripBtn { "3" }; // dotted / triplet, like Xfer's LFO Tool
    juce::Rectangle<int> tempoArea;
    int bpmTenths = 0, cycleTenths = 0;
    void updateTiming();
    std::vector<juce::Rectangle<int>> separators; // thin lines between the groups of the two bars (set by resized())
    ThemeToggle themeBtn;
    FrameRateButton fpsBtn;        // left of the light / dark button
    bool thirtyFps = false;
    KickButton kickSafeBtn { KickButton::Kind::simple }, kickPreciseBtn { KickButton::Kind::detailed },
               kickMaxBtn { KickButton::Kind::maximize };   // beside the Waveform knob, in both tabs (Maximize: Full Band only)
    HideCurveButton hideCurveBtn;       // view switches in the second bar, left of the bezier handles
    PlayheadButton playheadBtn;
    KickViewButton kickViewBtn;
    CombinedViewButton combinedBtn;
    CancelMarkButton cancelBtn;
    void syncViewButtons();
    KickHeading kickHeading;
    HistoryButton undoBtn { false }, redoBtn { true };
    juce::Slider gridBox;                                                                   // draggable number: grid lines + snap
    juce::Label rateL, depthL, smoothL, offsetL, waveL;

    using CA = juce::AudioProcessorValueTreeState::ComboBoxAttachment;
    using SA = juce::AudioProcessorValueTreeState::SliderAttachment;
    using BA = juce::AudioProcessorValueTreeState::ButtonAttachment;
    std::unique_ptr<CA> modeA;
    std::unique_ptr<SA> rateA, depthA, smoothA, offsetA, waveA;
    std::unique_ptr<BA> retrigA, bezierA, dotA, tripA, bypassA;
    std::unique_ptr<SA> gridA;

    bool multibandOn() const { return proc.apvts.getRawParameterValue("mb")->load() > 0.5f; }
    void bindRate();  // one knob: snaps to note values in Sync mode, free Hz otherwise
    void updateTab(); // show the Single or the Multiband tab
    void setMultiband(bool on);
    void timerCallback() override // automation / project load changed "mb" or the dotted / triplet switches
    {
        updateTiming();
        undoBtn.setEnabled(proc.canUndo());
        redoBtn.setEnabled(proc.canRedo());
        triggerBtn.setLit(proc.apvts.getRawParameterValue("trigger")->load() > 0.5f);
        alignBtn.setLit(proc.apvts.getRawParameterValue("alignMs")->load() > 0.004f || proc.apvts.getRawParameterValue("adaptive")->load() > 0.5f);
        fxBtn.setLit(proc.apvts.getRawParameterValue("ringAmt")->load() > 0.0004f || proc.apvts.getRawParameterValue("spectraAmt")->load() > 0.0004f);
        syncViewButtons();
        if (multibandOn() != shownMb) updateTab();
        else if (!shownMb) rate.updateText();   // cheap: only touches the label if the text really changed
    }

    bool shownMb = false;

    // The one animation clock. Everything that moves is redrawn in the same step, because each window update has a
    // large fixed cost: separate timers meant more updates than there is anything new to show. About 60 steps a second
    // (every refresh at 60 Hz, every 2nd at 120 or 144 Hz), or 30 if the user picked that to save CPU.
    double lastStepMs = 0.0;
    juce::VBlankAttachment clock { this, [this] {   // keep last: it can fire as soon as it exists
        const double now = juce::Time::getMillisecondCounterHiRes();
        if (now - lastStepMs < animationStepMs()) return;
        lastStepMs = now;
        animate();
    } };
};
