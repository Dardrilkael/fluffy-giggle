// apps/circsim_editor - stage 3, the editor app (docs/CIRCSIM_PLAN.md).
//
// The host's whole job, the shell_example's shape: a document type
// (the .csim schematic whose every edit rides the undo stack), five
// panels (the schematic canvas, the symbol palette, the property grid,
// the problems list, the netlist view), the command set (the edit
// tools beside the shell's File/Window set) and a one-key settings
// schema. Everything else - menus, toolbar, docking, palette, toasts,
// recents, autosave/crash recovery, session restore, the ordered
// shutdown - is the shell's.
//
// The bare editor keys (R rotate, M mirror, W wire, L label, F fit,
// Delete, Esc) live on the shortcut resolver's PANEL rung: they answer
// only while the Schematic panel is the active panel, and the
// resolver's text rule keeps them quiet while a field holds the
// keyboard (the app reports the text_editing rung while the Properties
// panel saw a focused field last frame - one frame of settle, the same
// cadence every gui claim rides).

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <ws/app/command.hpp>
#include <ws/app/shortcut.hpp>
#include <ws/app/undo.hpp>
#include <ws/input/event.hpp>
#include <ws/input/input.hpp>
#include <ws/jobs/job_system.hpp>
#include <ws/platform/dialogs.hpp>
#include <ws/platform/locations.hpp>
#include <ws/platform/messagebox.hpp>
#include <ws/platform/paths.hpp>
#include <ws/settings/schema.hpp>
#include <ws/settings/settings.hpp>
#include <ws/ui/app.hpp>
#include <ws/ui/gui/gui_context.hpp>
#include <ws/ui/gui/job_progress.hpp>
#include <ws/ui/gui/layout_cursor.hpp>
#include <ws/ui/gui/theme.hpp>

#include "ui_painters.hpp"
#include "ui_style.hpp"
#include <ws/ui/gui/widgets.hpp>
#include <ws/ui/renderer2d.hpp>
#include <ws/ui/shell/errors.hpp>
#include <ws/ui/shell/shell.hpp>

#include "canvas_panel.hpp"
#include "editor.hpp"
#include "export_flow.hpp"
#include "sound.hpp"
#include "results_panel.hpp"
#include "side_panels.hpp"

#include <ws/circsim/overlay.hpp>
#include <ws/circsim/png.hpp>  // render_schematic_png: the Export PNG button

#ifdef _WIN32
#include <ws/platform/single_instance.hpp>
#endif

#ifdef __ANDROID__
// The android entry (the playground/chatter shape): native_app_glue's
// handle, the activity's package paths, and a CWD that lands somewhere
// writable. All behind the guard - a desktop TU never sees the NDK.
#include <unistd.h>

#include <android_native_app_glue.h>  // android_app + the android_main contract

#include "android_saf.hpp"  // the SAF bridge (the pickers + the write-
                               // through fs; the data policy is
                               // ws::platform/saf.hpp)

namespace {

// The glue handle android_main() received, read once by on_setup()
// (the shell needs it through AppConfig; the app TU keeps its own copy
// for the activity paths the locations build reads).
android_app* g_android_app = nullptr;

}  // namespace
#endif

namespace {

namespace gui = ws::ui::gui;
namespace shell = ws::ui::shell;
using gui::GuiContext;
using gui::LayoutCursor;

// The GLFW key codes the app's own chords ride (the workspace's plain
// int convention).
constexpr int kKeyR = 82;
constexpr int kKeyM = 77;
constexpr int kKeyW = 87;
constexpr int kKeyL = 76;
constexpr int kKeyF = 70;
constexpr int kKeyY = 89;  // Ctrl+Y - the standard redo chord
constexpr int kKeyZ = 90;
constexpr int kKeyC = 67;  // Ctrl+C - copy (the panel rung: a focused
                          // text field keeps its own selection chords)
constexpr int kKeyV = 86;  // Ctrl+V - paste
constexpr int kKeyD = 68;  // Ctrl+D - duplicate
constexpr int kKeyP = 80;  // P - the probe tool's arm key
constexpr int kF1 = 290;
// F8 = 297 (GLFW_KEY_F8): the problems walk's chord pair. Spelled
// here rather than ws::input::keys because the input lib only names
// the keys the GUI itself gives meaning to (the app TU's own rule,
// the kF1 beside it).
constexpr int kF8 = 297;
constexpr int kLeftSuper = 343;   // GLFW_KEY_LEFT_SUPER
constexpr int kRightSuper = 347;  // GLFW_KEY_RIGHT_SUPER

// --- the font faces, resolved at the platform boundary (the gallery's
// rule: the app picks them, the first candidate that exists answers).

#ifdef __ANDROID__
constexpr const char* kUiFontPath = "/system/fonts/Roboto-Regular.ttf";
constexpr const char* kExtraFontPath =
    "/system/fonts/NotoSansCJK-Regular.ttc";
constexpr const char* kMonoFontPath = "/system/fonts/DroidSansMono.ttf";
#elif defined(_WIN32)
constexpr const char* kUiFontPath = "C:/Windows/Fonts/segoeui.ttf";
constexpr const char* kExtraFontPath = "C:/Windows/Fonts/msyh.ttc";
constexpr const char* kMonoFontPath = "C:/Windows/Fonts/consola.ttf";
#else
// A posix dev box: dejavu (Debian/Fedora), then liberation (RH/
// Ubuntu). A missing face degrades to the fontless label bars by
// design - the app still builds and runs for a look.
constexpr const char* kUiFontPath =
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf";
constexpr const char* kExtraFontPath =
    "/usr/share/fonts/truetype/chinese/NotoSansSC-Regular.ttf";
constexpr const char* kMonoFontPath =
    "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf";
#endif

[[nodiscard]] bool file_exists(const char* path) {
    return std::filesystem::exists(path);
}

[[nodiscard]] const char* font_or(const char* primary, const char* fallback) {
    return file_exists(primary) ? primary : fallback;
}

// The bake pair follows the ACTIVE chrome's brightness (the P1b rule):
// the dark stock's light-on-dark text wants the boldening pair, the
// light stock's dark-on-light text the near-identity one. The shell's
// theme is a live setting, so the fonts re-bake when it flips.
[[nodiscard]] ws::ui::r2d::FontBakeOptions bake_options_for(bool dark) {
    return dark ? ws::ui::r2d::FontBakeOptions::dark_chrome()
                : ws::ui::r2d::FontBakeOptions::light_chrome();
}

// The UI face: the BUNDLED Inter by default (the stock look, identical
// on every platform - no system font walk), with a path override for
// custom fonts: WS_FONT_PATH wins when it is set and loadable, the
// bundled face answers otherwise. The caller's options carry the
// theme-brightness pick.
[[nodiscard]] ws::ui::r2d::Font load_ui_font(
    float pixel_height, const ws::ui::r2d::FontBakeOptions& options) {
#if defined(_WIN32)
  char* custom = nullptr;
  size_t len = 0;
  _dupenv_s(&custom, &len, "WS_FONT_PATH");
  const char* custom_c = custom;
#else
  const char* custom_c = std::getenv("WS_FONT_PATH");
#endif
  if (custom_c) {
    ws::ui::r2d::Font loaded =
        ws::ui::r2d::load_font(custom_c, pixel_height, options);
    if (!loaded.empty()) {
#if defined(_WIN32)
      free(custom);
#endif
      return loaded;
    }
    // A dead override falls through to the bundled face.
  }
#if defined(_WIN32)
  free(custom);
#endif
  return ws::ui::r2d::load_default_font(pixel_height, options);
}

// The mono face, the same override ladder for the data runs (the
// netlist, the problems rows, the measurements): WS_MONO_FONT_PATH
// wins when it is set and loadable, and the BUNDLED JetBrains Mono
// answers otherwise - the stock look on every platform, the same rule
// load_ui_font gives the UI face (the pre-typography pass walked the
// system mono paths instead, so a box without one silently lost its
// columns).
[[nodiscard]] ws::ui::r2d::Font load_mono_font(
    float pixel_height, const ws::ui::r2d::FontBakeOptions& options) {
#if defined(_WIN32)
  char* custom = nullptr;
  size_t len = 0;
  _dupenv_s(&custom, &len, "WS_MONO_FONT_PATH");
  const char* custom_c = custom;
#else
  const char* custom_c = std::getenv("WS_MONO_FONT_PATH");
#endif
  if (custom_c) {
    ws::ui::r2d::Font loaded =
        ws::ui::r2d::load_font(custom_c, pixel_height, options);
    if (!loaded.empty()) {
#if defined(_WIN32)
      free(custom);
#endif
      return loaded;
    }
    // A dead override falls through to the bundled face.
  }
#if defined(_WIN32)
  free(custom);
#endif
  return ws::ui::r2d::load_default_mono_font(pixel_height, options);
}

// --- the app ----------------------------------------------------------------

class CircsimApp final : public ws::ui::App {
  public:
    explicit CircsimApp(ws::ui::AppConfig config)
        : ws::ui::App(std::move(config)) {}

    // The ordered exit: the shell's shutdown (jobs cancelled, panels
    // closed, state files written) runs while every member is still
    // live, then the final drain lands the last completions.
    ~CircsimApp() override {
        if (shell_ != nullptr) {
            (void)shell_->shutdown();
        }
        jobs_.drain();
    }

  protected:
    void on_setup() override {
        ws::core::warn("circsim: on_setup() starting");
        install_clipboard(gui_);
        // The ime-rect seam: the focused Properties field's bounds ride
        // it, and the Android host answers by showing the soft keyboard
        // (the desktop hosts keep the headless no-op - their OS owns the
        // keyboard). Without this call a tap on a text field focuses it
        // and then nothing opens.
        install_ime_rect(gui_);
        ws::core::warn("circsim: install_clipboard done");
        install_job_system(jobs_);
        ws::core::warn("circsim: install_job_system done");

        // The faces (the shell_example's shape): the BUNDLED Inter
        // (regular + semibold) baked at the brightness pick, the CJK
        // carrier stacked under it, and the netlist panel's mono face
        // beside them.
        scale_ = ui_scale();
        ws::core::warn("circsim: ui_scale={}", scale_);
        rebuild_fonts();
        ws::core::warn("circsim: rebuild_fonts done");

        // The settings schema: the shell reads shell.theme itself.
        declare_settings();
        ws::core::warn("circsim: declare_settings done");

        // The live edit loop's armed state mirrors the PERSISTED setting
        // from frame one (a session that ended auto-on starts auto-on),
        // and the loop's clock origin is whatever moment setup ran - only
        // the DIFFERENCE ever feeds the policy, so any origin is as good.
        editor_.live.enabled = auto_run_enabled();
        editor_.live.settle_s = auto_run_settle();
        // The sound effects' arming rides the same shape: the setting's
        // mirror, and the host's device attempt. The host sets up even
        // when disabled (the device probe is once, not per toggle; a
        // machine with no audio simply runs silent and the toggle
        // still works as the preference for the next machine).
        editor_.sound.enabled = sound_enabled();
        sound_.setup();
        clock_start_ = std::chrono::steady_clock::now();

        // The shell.
        shell::ShellConfig config;
        config.app_name = "circsim editor";
#ifdef __ANDROID__
        // The activity's package dirs - the locations header's android
        // contract: the app TU installs LocationRoots (there is no
        // headless truth to compute; os_location refuses). internal-
        // DataPath is the app's private files dir (the shell's state
        // files, the autosaves), externalDataPath the user-visible one
        // (Documents answers it: "the folder saved files default to",
        // MTP-visible over USB when the SAF picker is not involved).
        const ws::platform::LocationRoots roots = [handle = g_android_app] {
            ws::platform::LocationRoots out;
            const char* const internal =
                handle != nullptr &&
                        handle->activity->internalDataPath != nullptr
                    ? handle->activity->internalDataPath
                    : ".";
            const char* const external =
                handle != nullptr &&
                        handle->activity->externalDataPath != nullptr
                    ? handle->activity->externalDataPath
                    : nullptr;
            const std::string app_dir =
                ws::platform::join_path(internal, "circsim editor");
            out.config = app_dir;
            out.data = app_dir;
            out.cache = ws::platform::join_path(app_dir, "cache");
            out.documents =
                external != nullptr ? std::string{external}
                                    : ws::platform::join_path(app_dir,
                                                              "Documents");
            out.temp = out.cache;
            return out;
        }();
        const ws::platform::Locations where{roots};
#else
        const ws::platform::Locations where{"circsim editor"};
#endif
        if (where.ensure(ws::platform::Location::data)) {
            const auto dir = where.get(ws::platform::Location::data);
            if (dir.has_value()) {
                config.config_dir =
                    ws::platform::join_path(dir.value(), "shell");
            }
        }
        if (config.config_dir.empty()) {
            config.config_dir = ".";  // the degenerate fallback
        }
        config.fs = &doc_fs();
#ifdef _WIN32
        dialogs_ = ws::platform::make_file_dialogs();
        config.dialogs = dialogs_.get();
#elif defined(__ANDROID__)
        // The SAF bridge's pickers, when init wired them; the
        // documented refusal otherwise (a failed bridge init means the
        // APK is broken - the Open/Save commands honestly no-op).
        if (ws::platform::FileDialogs* saf = ws::platform::saf::dialogs()) {
            config.dialogs = saf;
        } else {
            dialogs_ =
                std::make_unique<ws::platform::UnavailableFileDialogs>();
            config.dialogs = dialogs_.get();
        }
#else
        // The posix dev box: the documented refusal (the workspace's
        // desktop is Windows; the Unavailable* class is the same answer
        // a failed SAF bridge gets).
        dialogs_ = std::make_unique<ws::platform::UnavailableFileDialogs>();
        config.dialogs = dialogs_.get();
#endif
        dialogs_service_ = config.dialogs;
        config.jobs = &jobs_;
        shell_ = std::make_unique<shell::AppShell>(config, commands_,
                                                   resolver_, *settings_);

        // The document factory: every open path is a .csim schematic.
        shell_->set_document_factory(
            [this](const std::string& path)
                -> ws::core::Result<std::unique_ptr<shell::Document>> {
                if (!path.empty()) {
                    const std::string lower = [&] {
                        std::string out(path);
                        std::transform(out.begin(), out.end(), out.begin(),
                                       [](unsigned char c) {
                                           return static_cast<char>(
                                               std::tolower(c));
                                       });
                        return out;
                    }();
                    // ends_with, not a sized compare: the stage-3 check
                    // compared the last 4 chars with ".csim" (5 chars)
                    // - never equal, so EVERY open and session restore
                    // was refused. Caught by the stage-4 visual gate.
                    if (!lower.ends_with(".csim")) {
                        return ws::core::unexpected<ws::core::Error>(
                            ws::core::make_error(
                                static_cast<std::int32_t>(
                                    shell::ShellError::document),
                                "circsim editor",
                                "'" + path + "' is not a .csim schematic"));
                    }
                }
                return std::make_unique<editor::SchematicDocument>(
                    path, doc_fs());
            });

        register_panels();
        register_commands();
        // The menu bar (F2): the standard run first - File, Edit,
        // View - then the app's own domains (Place, Circuit), Help
        // last. View before Circuit is the desktop convention (View
        // is chrome, Circuit is the app's work).
        shell_->set_menu_specs({
            {"&File", "File"},
            {"&Edit", "Edit"},
            {"&Arrange", "Arrange"},
            {"&View", "View"},
            {"&Place", "Place"},
            {"&Circuit", "Circuit"},
            {"&Help", "Help"},
        });
        // The toolbar (F1): four groups, separated by "|" rules -
        // file (new/open/save), edit (undo/redo/delete), tools
        // (rotate/mirror/wire), run (ERC/simulate/export). The same
        // commands the menus expose, the same live chord hints in the
        // tooltips.
        shell_->set_toolbar_commands({
            "shell.new_document",
            "shell.open_document",
            "shell.save_document",
            "|",
            "app.undo",
            "app.redo",
            "app.delete",
            "|",
            "app.rotate_cw",
            "app.mirror",
            "app.wire",
            "|",
            "circuit.erc",
            "circuit.run",
            "circuit.export_png",
        });
        // The toolbar's icons: the chrome actions wear the built-in
        // set's standard glyphs (floppy, arrows, bin...) with their
        // name + chord in the tooltip; circuit.run keeps its text
        // button - Simulate is the one act that deserves the word -
        // and circuit.export_png rides beside it as the second text
        // button (the icon set has no picture glyph, and "Export PNG"
        // says what it does in two words).
        shell_->set_toolbar_icons({
            {"shell.new_document", gui::Icon::document},
            {"shell.open_document", gui::Icon::folder},
            {"shell.save_document", gui::Icon::save},
            {"app.undo", gui::Icon::undo},
            {"app.redo", gui::Icon::redo},
            {"app.delete", gui::Icon::trash},
            {"app.rotate_cw", gui::Icon::rotate},
            {"app.mirror", gui::Icon::mirror},
            {"app.wire", gui::Icon::wire},
            {"circuit.erc", gui::Icon::clipboard_check},
        });
        shell_->set_status_job_provider([this] { return status_jobs(); });

        // The editor wiring.
        editor_.shell = shell_.get();
        editor_.jobs = &jobs_;
        editor_.toasts = &shell_->toasts();
        editor_.font = font_.empty() ? nullptr : &font_;
        editor_.font_mono = font_mono_.empty() ? nullptr : &font_mono_;
        editor_.font_canvas = font_canvas_.empty() ? nullptr : &font_canvas_;
        editor_.set_status = [this](std::string text) {
            shell_->set_status(std::move(text));
        };
        editor_.export_results = [this](bool json) { export_run(json); };
        editor_.export_table_csv = [this]() { export_table_csv(); };
        editor_.export_plot_png = [this]() { export_plot_png(); };
        // The Results header's Auto checkbox rides the one write path
        // (persist the setting, mirror the flag, kill the countdown).
        editor_.set_auto_run = [this](bool on) { set_auto_run(on); };
        // The Simulation tab's settle row (persist
        // circuit.auto_run_settle, mirror live.settle_s).
        editor_.set_auto_run_settle = [this](double seconds) {
            set_auto_run_settle(seconds);
        };
        // The sound effects' play seam: the editor's policy answered a
        // moment, the host owns the speaker. The cue's index arrives as
        // an int (the seam's shape), the gain is the persisted volume's
        // live read (a volume change needs no restart).
        editor_.play_sound = [this](int cue) {
            sound_.play(cue, static_cast<float>(sound_volume()));
        };
        // The Netlist panel's Copy button needs no wiring of its own:
        // it rides the gui's clipboard seam, which install_clipboard
        // above wired to this window (GLFW's set on desktop; Android's
        // reaches the ClipboardManager through the JNI - either way the
        // seam is installed, and the button answers).

        (void)shell_->startup();

        // First run: the default layout (a returning run restores what
        // it saved).
        if (shell_->panel_host().instances().empty()) {
            (void)shell_->panel_host().open(shell_->panels(), "canvas");
            (void)shell_->panel_host().open(shell_->panels(), "palette");
            (void)shell_->panel_host().open(shell_->panels(), "properties");
            (void)shell_->panel_host().open(shell_->panels(), "problems");
        }
        if (shell_->documents().count() == 0) {
            (void)shell_->documents().new_document();
        }
        watch_active_document(true);
        update_problems_tab();
    }

    // The files the OS dropped: straight into the shell (the drop IS an
    // open, the shell's own rule).
    void on_event(ws::input::Event& event) override {
        if (event.type() == ws::input::EventType::FileDropped) {
            const auto& dropped =
                static_cast<const ws::input::FileDroppedEvent&>(event);
            shell_->handle_dropped_files(dropped.paths);
            return;
        }
        if (event.type() == ws::input::EventType::WindowClose) {
            // F3's interception: the OS asked for the window to die.
            // Hold the window open and hand the question to the shell
            // - a clean document quits now (request_quit fires the
            // teardown below); a dirty one raises the save prompt,
            // and its answer quits. set_closable(false) takes GLFW's
            // own close flag back down (the event is already out), so
            // the loop keeps running while the prompt is up.
            set_closable(false);
            shell_->request_quit([this] {
                set_closable(true);
                request_stop();
            });
        }
    }

    // Idle-frame pacing's app-side input (AppConfig::idle_frame_pacing,
    // opt-in through CIRCSIM_IDLE_FRAMES): the editor's own motion - the
    // camera glide, the locate pulse, a playing sweep - which nothing
    // announces with an event, the gui's animators (hover fades, panel
    // slides), and the autorun probe's wall-clock fire.
    [[nodiscard]] bool wants_frame() const override {
        // The live loop's working set keeps the frames coming: an armed
        // countdown must still be firing when its window closes (an idle
        // app that stopped drawing would never re-run), a run in flight
        // or queued must keep its indicator breathing. Pure view state
        // (auto armed, nothing pending, nothing running) does NOT ask
        // for frames - the loop is then fully reactive to edits.
        const bool live_working = editor_.run_in_flight ||
                                   editor_.live.pending ||
                                   (editor_.live.enabled &&
                                    editor_.live.dirty);
        return editor_.animating || live_working || gui_.wants_redraw() ||
               autorun_secs_ > 0.0f;
    }

    void on_update() override {
        namespace r2d = ws::ui::r2d;

        // Cleared before the panels draw: the Schematic panel sets it
        // again if it is drawn and still moving.
        editor_.animating = false;

        // The autorun probe (debug): CIRCSIM_AUTORUN_SECS fires the
        // simulate command N seconds in, so the simulate path can be
        // reproduced headless - the same command the Ctrl+Enter chord
        // and the Circuit menu both ride. Harmless without the
        // variable set.
        if (!autorun_checked_) {
            autorun_checked_ = true;
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996)  // the debug probe reads an env var
#endif
            if (const char* env = std::getenv("CIRCSIM_AUTORUN_SECS")) {
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
                autorun_secs_ = static_cast<float>(std::atof(env));
            }
            ws::core::warn("circsim: autorun {}",
                           autorun_secs_ > 0.0f ? "armed" : "off");
        }
        if (autorun_secs_ > 0.0f) {
            const auto now = std::chrono::steady_clock::now();
            if (autorun_start_.time_since_epoch().count() == 0) {
                autorun_start_ = now;
            } else if (std::chrono::duration<float>(now - autorun_start_)
                           .count() >= autorun_secs_) {
                autorun_start_ = now;
                ++autorun_fires_;
                ws::core::warn("circsim: autorun firing circuit.run #{}",
                               autorun_fires_);
                const ws::core::Status st = commands_.execute("circuit.run");
                ws::core::warn("circsim: autorun circuit.run #{} -> {}",
                               autorun_fires_,
                               st.has_value() ? "ok" : "failed");
            }
        }

        // The lazy CJK bake: a small batch per frame, both fonts.
        (void)r2d::font_bake_pending(font_, 8u);
        (void)r2d::font_bake_pending(font_mono_, 8u);

        // The active document watch (a switch re-points the editor and
        // clears every per-document surface).
        watch_active_document(false);

        // --- the live edit loop's one frame tick ---------------------------
        //
        // The clock feed and the fire decision, before the panels draw so
        // a fired run's status lands this same frame. The wall clock is
        // the editor's own steady_clock (monotonic, frame-rate-agnostic -
        // a countdown must not run faster because the GPU did), and a
        // focused Properties field pauses the countdown instead of
        // firing under the typing: the field's own commit (an undo push)
        // re-arms from zero, which is exactly the settle a typing hand
        // means.
        {
            const auto now = std::chrono::steady_clock::now();
            editor_.live.now_s =
                std::chrono::duration<double>(now - clock_start_).count();
            // The indicator's pulse phase rides the same feed (one
            // source of time, the header's dot and the policy's
            // deadlines can never disagree about "when it is") over the
            // LiveRun's own period constant.
            editor_.live.pulse_t =
                std::fmod(editor_.live.now_s,
                          editor::Editor::LiveRun::kPulsePeriod);
            // The sound cooldowns ride the SAME clock too (the policy
            // is a sibling of the live loop's, not a second citizen:
            // one source of time, the tick and the chime can never
            // disagree about "when it is") - and the host reaps its
            // finished one-shots here, the wavplayer's own cadence.
            editor_.sound.now_s = editor_.live.now_s;
            sound_.update();
            // The editor's mirror of the flight state: the panels read
            // Editor (they cannot see this class), so the app keeps the
            // mirror honest at the frame's head - cheap, and the only
            // two flip moments (submit/delivery) ride the same write.
            editor_.run_in_flight = run_job_.busy();
            if (editor_.text_field_focused) {
                editor_.live.settle();
            } else if (editor_.live.tick(run_job_.busy())) {
                submit_run();
            }
        }

        // The chord loop, before the frame (the gallery's rule): the
        // rung is the text_editing one while a field held the keyboard
        // last frame - the resolver's text rule then keeps the panel
        // rung's bare keys (R/M/W/L/F/Del) out of the field, while the
        // control-carrying chords (undo, run) still answer.
        const ws::input::InputFrame& frame_in = ws::input::frame_input();
        resolve_chords(frame_in);

        gui_.begin_frame(frame_in);
        r2d::begin();
        const r2d::FrameSize frame = r2d::frame_size();
        gui_.begin_layer(gui::Layer::base);
        // The shell still owns dark-vs-light (the shell.theme setting); the
        // editor swaps the stock gray chrome for its own palette.
        gui::ChromeTheme theme =
            editor::style::accent_chrome(shell_->theme(), accent_key())
                .scaled(scale_);
        // The primary action (Simulate) wears the accent face.
        theme.painters = &editor::style::painters();
        const bool dark = gui::is_dark(theme);
        // The OS title bar follows the chrome (it was a white strip over
        // a dark app): pushed once, then again only when the theme flips.
        if (++title_bar_frames_ == 30) {
            title_bar_dark_ = -1;  // one re-push after the window has settled
        }
        if (title_bar_dark_ != (dark ? 1 : 0)) {
            title_bar_dark_ = dark ? 1 : 0;
            set_title_bar_theme(dark, theme.bar_bg >> 8, theme.text >> 8);
        }
        if (dark != font_dark_) {
            font_dark_ = dark;
            rebuild_fonts();
        }
        theme.font = font_.empty() ? nullptr : &font_;
        theme.font_strong = font_strong_.empty() ? nullptr : &font_strong_;
        theme.font_mono = font_mono_.empty() ? nullptr : &font_mono_;
        shell_->draw(gui_, theme,
                     gui::Rect{0.0f, 0.0f, frame.width, frame.height});
        gui_.end_layer();
        r2d::end();
        r2d::set_layer(0);
        gui_.end_frame();

        // The composed title, handed to the OS window when it changes.
        const std::string title = shell_->window_title();
        if (title != last_title_) {
            set_title(title);
            last_title_ = title;
        }

#ifdef __ANDROID__
        // A save whose push to the picked SAF location was refused:
        // the local save stood (the write-through seam's own policy),
        // so this is a warning toast, never an error one - drained
        // here, between frames, where the toast store is safe to touch.
        if (const std::optional<std::string> refused =
                ws::platform::saf::take_push_error()) {
            editor_.toast("saved locally - the picked location refused "
                          "the write: " + *refused,
                          gui::ToastSeverity::warning);
        }
#endif
    }

  private:
    // The faces, re-baked on demand: the bundled Inter (regular + the
    // semibold HEADING bake, a step larger than the body - the font
    // hierarchy's own pair) at the brightness pick, the bundled
    // JetBrains Mono beside them, the past-ASCII carriers stacked under
    // each. A theme flip calls this again - a bake is a snapshot of its
    // options.
    void rebuild_fonts() {
        const ws::ui::r2d::FontBakeOptions bake = bake_options_for(font_dark_);
        font_ = load_ui_font(16.0f * scale_, bake);
        if (!font_.empty()) {
            // The primary face re-stacks for its own past-ASCII glyphs
            // (Latin-1 supplements), then the Han carrier under it.
            (void)ws::ui::r2d::font_add_face(
                font_, font_or(kUiFontPath, kExtraFontPath), 0);
            (void)ws::ui::r2d::font_add_face(font_, kExtraFontPath, 1);
        }
        // The canvas-label face: the UI face's own bake in the SDF mode -
        // same face, same size, same advances, but the pages carry
        // distance fields and draw_text routes it through the shader's
        // analytic ramp, so net/pin/part labels stay sharp at any zoom or
        // rotation. The chrome keeps the snapped bitmap font (1:1 UI text
        // reads crisper from its own texel-on-pixel snap); a canvas label
        // under the camera has no such grid to land on.
        font_canvas_ = load_ui_font(16.0f * scale_, bake.with_sdf());
        if (!font_canvas_.empty()) {
            // The label face answers the same carriers as the UI face -
            // a zoomed label must never degrade to the tofu box one zoom
            // level past the ASCII bake.
            (void)ws::ui::r2d::font_add_face(
                font_canvas_, font_or(kUiFontPath, kExtraFontPath), 0);
            (void)ws::ui::r2d::font_add_face(font_canvas_, kExtraFontPath, 1);
        }
        // The heading face: the semibold at 18 px against the body's
        // 16 - "bold and slightly larger", the typography brief's own
        // hierarchy rung. gui::heading() follows whatever size this
        // bake carries; one font stays one (weight, size) pair.
        font_strong_ = ws::ui::r2d::load_default_font(
            ws::ui::r2d::DefaultFontWeight::semibold, 18.0f * scale_, bake);
        if (!font_strong_.empty()) {
            // The strong face answers the same carriers - and the same
            // face-0 fallback as font_ above (a box whose dejavu is
            // missing must not build a strong face whose Latin-1
            // supplement rides the CJK carrier instead: the two faces
            // would disagree about every past-ASCII glyph).
            (void)ws::ui::r2d::font_add_face(
                font_strong_, font_or(kUiFontPath, kExtraFontPath), 0);
            (void)ws::ui::r2d::font_add_face(font_strong_, kExtraFontPath, 1);
        }
        // The data face (netlist, problems, measurements): the bundled
        // JetBrains Mono through the same override ladder as the UI
        // face, the system mono stacked under it for its past-ASCII
        // glyphs, the Han carrier under that.
        font_mono_ = load_mono_font(15.0f * scale_, bake);
        if (!font_mono_.empty()) {
            (void)ws::ui::r2d::font_add_face(
                font_mono_, font_or(kMonoFontPath, kExtraFontPath), 0);
            (void)ws::ui::r2d::font_add_face(font_mono_, kExtraFontPath, 1);
        }
    }

    void declare_settings() {
        using ws::settings::SettingDesc;
        using ws::settings::SettingType;
        using ws::settings::SettingValue;
        SettingDesc theme{"shell.theme", SettingType::text,
                          SettingValue::text("dark"), {},
                          "the chrome: dark or light", "shell"};
        (void)schema_.declare(std::move(theme));
        SettingDesc accent{"editor.accent", SettingType::text,
                           SettingValue::text("indigo"), {},
                           "the chrome's accent color: indigo, violet, sky, "
                           "teal, emerald, amber or rose",
                           "editor"};
        (void)schema_.declare(std::move(accent));
        // The live edit loop's arming: Results header Auto / Circuit menu
        // Auto-Run. Off by default - the batch act (Run) is the act the
        // stage-3 story taught, and a slow deck on a phone must not fire
        // itself on every edit.
        SettingDesc auto_run{"circuit.auto_run", SettingType::boolean,
                              SettingValue::boolean(false), {},
                              "re-run the simulation automatically after "
                              "edits settle (the live edit loop)",
                              "circuit"};
        (void)schema_.declare(std::move(auto_run));
        // The settle window (the Simulation tab's row): seconds an edit
        // waits before the re-run. A real setting with a reject range -
        // a hand-edited 0 or negative must be REFUSED at the store, not
        // silently clamped into a busy loop. 0.1 (snappy) to 2.0 (batch)
        // is the honest span: below 0.1 reads as instant anyway (the
        // frame rate is the floor), above 2 the loop stops feeling live.
        SettingDesc settle{"circuit.auto_run_settle", SettingType::real,
                           SettingValue::real(0.5),
                           {ws::settings::RangeConstraint{0.1, 2.0}},
                           "how long edits settle before the auto re-run "
                           "(seconds)",
                           "circuit"};
        (void)schema_.declare(std::move(settle));
        // The sound effects' pair: enabled (the Circuit menu's Sound
        // command, off by default - a quiet editor is the default
        // editor) and volume (0..1, the host's gain). The sounds are
        // synthesized at load (no asset files), so the setting pair is
        // all the user owns.
        SettingDesc sound_on{"sound.enabled", SettingType::boolean,
                             SettingValue::boolean(false), {},
                             "play sound effects (edits, run results)",
                             "sound"};
        (void)schema_.declare(std::move(sound_on));
        SettingDesc sound_vol{"sound.volume", SettingType::real,
                              SettingValue::real(0.7),
                              {ws::settings::RangeConstraint{0.0, 1.0}},
                              "the sound effects' loudness (0..1)",
                              "sound"};
        (void)schema_.declare(std::move(sound_vol));
        settings_ = std::make_unique<ws::settings::SettingsStore>(schema_);
    }

    // Sound settings' reads, the auto_run read's own shape: a missing
    // or unreadable value reads as OFF / the default, never as a
    // silent default ON.
    [[nodiscard]] bool sound_enabled() const {
        if (settings_ == nullptr) {
            return false;
        }
        const auto read = settings_->get<bool>("sound.enabled");
        return read && read->value;
    }

    [[nodiscard]] double sound_volume() const {
        if (settings_ == nullptr) {
            return 0.7;
        }
        const auto read = settings_->get<double>("sound.volume");
        return (read && read->value >= 0.0 && read->value <= 1.0)
                   ? read->value
                   : 0.7;
    }

    // The live loop's armed state, backed by the setting (the same read
    // shape accent_key uses): a missing/unreadable setting reads as OFF,
    // never as a silent default ON.
    [[nodiscard]] bool auto_run_enabled() const {
        if (settings_ == nullptr) {
            return false;
        }
        const auto read = settings_->get<bool>("circuit.auto_run");
        return read && read->value;
    }

    // The settle window's read (the tab's row shows this): the setting
    // is range-checked at declare, so an out-of-range value can only
    // arrive by hand-editing settings.json under a stale schema - the
    // read still refuses it (the store's own coerce answer) and this
    // clamps to the 0.5 default rather than arming a nonsense window.
    [[nodiscard]] double auto_run_settle() const {
        if (settings_ == nullptr) {
            return editor_.live.settle_s;
        }
        const auto read = settings_->get<double>("circuit.auto_run_settle");
        return read && read->value >= 0.1 && read->value <= 2.0
                   ? read->value
                   : 0.5;
    }

    // The toggle's one write path (menu, checkbox, command - all three
    // ride this): sets the user layer (so it persists), mirrors the
    // editor's live.armed, and KILLS any outstanding countdown - turning
    // auto OFF mid-burst must not fire a straggler run half a second
    // later, and turning it ON never inherits a stale deadline.
    void set_auto_run(bool on) {
        if (settings_ != nullptr) {
            (void)settings_->set(ws::settings::Layer::user,
                                  "circuit.auto_run", on);
        }
        editor_.live.enabled = on;
        editor_.live.off();
    }

    // The settle window's one write path (the tab's drag row): persists
    // circuit.auto_run_settle and mirrors live.settle_s. A change does
    // NOT re-time any deadline already counting down (the in-memory
    // deadline keeps its own arithmetic; only the NEXT edited() reads
    // the new window) - retiming mid-countdown would fire a run the
    // user just widened the window to avoid.
    void set_auto_run_settle(double seconds) {
        seconds = std::clamp(seconds, 0.1, 2.0);
        if (settings_ != nullptr) {
            (void)settings_->set(ws::settings::Layer::user,
                                  "circuit.auto_run_settle", seconds);
        }
        editor_.live.settle_s = seconds;
    }

    // The sound effects' device half: owns the ONE engine (ws::audio's
    // context is process-global, so nothing else may hold one), the
    // four synthesized cues loaded at setup, and the gain. A failure
    // anywhere in setup is a warned no-op - the editor runs silent on
    // a machine with no audio device (a headless bench, a CI runner, a
    // server session), never louder than a log line.
    class SoundHost {
    public:
        // Synthesizes the cues and opens the device. Idempotent: a
        // second call on a ready host is a no-op, a failed host keeps
        // its warned state (retrying per fire would spam the log).
        void setup() {
            if (ready_ || failed_) {
                return;
            }
            if (auto init = engine_.init(); !init) {
                ws::core::warn("circsim: audio device unavailable - "
                               "sound effects stay silent ({})",
                               init.error().message);
                failed_ = true;
                return;
            }
            bool all_loaded = true;
            for (int i = 0;
                 i < static_cast<int>(editor::SoundCue::error) + 1; ++i) {
                const editor::CueData pcm =
                    editor::synth_cue(static_cast<editor::SoundCue>(i));
                const ws::audio::SoundDesc desc{
                    pcm.samples.data(), pcm.frame_count(), 1,
                    pcm.sample_rate};
                auto sound = engine_.load_sound(desc);
                if (!sound) {
                    ws::core::warn("circsim: sound cue {} failed to load "
                                   "({})",
                                   i, sound.error().message);
                    all_loaded = false;
                    break;
                }
                cues_[static_cast<std::size_t>(i)] = *sound;
            }
            if (!all_loaded) {
                (void)engine_.shutdown();
                failed_ = true;
                return;
            }
            ready_ = true;
            ws::core::info("circsim: sound effects ready");
        }

        ~SoundHost() { (void)engine_.shutdown(); }

        // Plays a cue at the given gain. The editor's policy already
        // gated the moment (cooldowns); this is just the speaker.
        void play(int cue_i, float gain) {
            if (!ready_ || cue_i < 0 || cue_i > 3) {
                return;
            }
            (void)engine_.play(cues_[static_cast<std::size_t>(cue_i)],
                               gain);
        }

        // The main loop's reap (the wavplayer's own cadence): frees
        // finished one-shots' slots.
        void update() {
            if (ready_) {
                (void)engine_.update();
            }
        }

        [[nodiscard]] bool ready() const { return ready_; }

    private:
        ws::audio::AudioEngine engine_;
        ws::audio::SoundHandle cues_[4]{};
        bool ready_ = false;
        bool failed_ = false;
    };

    // The sound toggle's one write path (the Circuit menu's Sound
    // command): persists sound.enabled and mirrors editor_.sound.
    // Unlike set_auto_run there is no countdown to kill - the
    // cooldowns are view-state the policy owns per document anyway.
    void set_sound(bool on) {
        if (settings_ != nullptr) {
            (void)settings_->set(ws::settings::Layer::user,
                                  "sound.enabled", on);
        }
        editor_.sound.enabled = on;
    }

    // The volume's one write path (the three-chord ladder): persists
    // sound.volume. No in-memory mirror to hold - the host reads the
    // setting live at every play (a volume change needs no restart
    // and no re-synthesis, the cues are PCM copies in the engine).
    void set_sound_volume(double v) {
        v = std::clamp(v, 0.0, 1.0);
        if (settings_ != nullptr) {
            (void)settings_->set(ws::settings::Layer::user,
                                  "sound.volume", v);
        }
    }

    // The accent the View menu's picker last chose (the user layer, so it
    // persists with the rest of settings.json); an unreadable value reads
    // as the default and ui_style's accent_preset() maps the unknown ones.
    [[nodiscard]] std::string accent_key() const {
        if (settings_ == nullptr) {
            return "indigo";
        }
        const auto read = settings_->get<std::string>("editor.accent");
        return read ? read->value : std::string{"indigo"};
    }

    void register_panels() {
        // The schematic canvas - scoped_shortcuts is the point: the
        // panel rung is live while it is the active panel, which is
        // where the editor's bare keys bind.
        shell::PanelDesc canvas;
        canvas.id = "canvas";
        canvas.title = "Schematic";
        canvas.placement.area = shell::DockPlacement::Area::center;
        canvas.scoped_shortcuts = true;
        canvas.draw = [this](GuiContext& g, LayoutCursor& l,
                             const gui::ChromeTheme& t,
                             const shell::PanelInstance&) {
            editor::draw_canvas_panel(editor_, g, l, t);
        };
        (void)shell_->panels().add(std::move(canvas));

        shell::PanelDesc palette;
        palette.id = "palette";
        palette.title = "Palette";
        palette.placement.area = shell::DockPlacement::Area::left;
        palette.placement.weight = 0.14f;  // ~14% of the window
        palette.draw = [this](GuiContext& g, LayoutCursor& l,
                              const gui::ChromeTheme& t,
                              const shell::PanelInstance&) {
            editor::draw_palette_panel(editor_, g, l, t);
        };
        (void)shell_->panels().add(std::move(palette));

        shell::PanelDesc properties;
        properties.id = "properties";
        properties.title = "Properties";
        properties.placement.area = shell::DockPlacement::Area::right;
        // Of the canvas leaf (86% after the palette): ~24% overall,
        // leaving the schematic ~62%.
        properties.placement.weight = 0.28f;
        properties.draw = [this](GuiContext& g, LayoutCursor& l,
                                 const gui::ChromeTheme& t,
                                 const shell::PanelInstance&) {
            editor::draw_properties_panel(editor_, g, l, t);
        };
        (void)shell_->panels().add(std::move(properties));

        shell::PanelDesc problems;
        problems.id = "problems";
        problems.title = "Problems";
        problems.placement.area = shell::DockPlacement::Area::bottom;
        problems.placement.at_root = true;  // full width under all columns
        problems.placement.weight = 0.18f;  // a drawer, not a second canvas
        problems.draw = [this](GuiContext& g, LayoutCursor& l,
                               const gui::ChromeTheme& t,
                               const shell::PanelInstance&) {
            editor::draw_problems_panel(editor_, g, l, t);
        };
        (void)shell_->panels().add(std::move(problems));

        shell::PanelDesc netlist;
        netlist.id = "netlist";
        netlist.title = "Netlist";
        netlist.placement.area = shell::DockPlacement::Area::center;  // tab
        // with Problems (the last leaf: the bottom strip)
        netlist.draw = [this](GuiContext& g, LayoutCursor& l,
                              const gui::ChromeTheme& t,
                              const shell::PanelInstance&) {
            editor::draw_netlist_panel(editor_, g, l, t);
        };
        (void)shell_->panels().add(std::move(netlist));

        shell::PanelDesc results;
        results.id = "results";
        results.title = "Results";
        results.placement.area = shell::DockPlacement::Area::center;  // tab
        results.draw = [this](GuiContext& g, LayoutCursor& l,
                             const gui::ChromeTheme& t,
                             const shell::PanelInstance&) {
            editor::draw_results_panel(editor_, g, l, t);
        };
        (void)shell_->panels().add(std::move(results));
    }

    // --- the command set ----------------------------------------------------

    void register_commands() {
        using ws::app::Command;
        using ws::app::Mod;

        const auto add = [this](Command command) {
            (void)commands_.add(std::move(command));
        };

        Command undo_cmd;
        undo_cmd.id = "app.undo";
        undo_cmd.label = "Undo";
        undo_cmd.category = "Edit";
        undo_cmd.shortcut = {kKeyZ, Mod::control};
        undo_cmd.enabled = [this] {
            return editor_.doc != nullptr && editor_.doc->undo().can_undo();
        };
        undo_cmd.execute = [this](std::string_view) {
            if (editor_.doc != nullptr) {
                (void)editor_.doc->undo().undo();
            }
        };
        add(std::move(undo_cmd));

        Command redo_cmd;
        redo_cmd.id = "app.redo";
        redo_cmd.label = "Redo";
        redo_cmd.category = "Edit";
        // Ctrl+Y, the standard redo chord (the declared default the
        // menus and the toolbar tooltip hint); Ctrl+Shift+Z rides
        // beside it as the alias below - the text editor's habit keeps
        // answering.
        redo_cmd.shortcut = {kKeyY, Mod::control};
        redo_cmd.enabled = [this] {
            return editor_.doc != nullptr && editor_.doc->undo().can_redo();
        };
        redo_cmd.execute = [this](std::string_view) {
            if (editor_.doc != nullptr) {
                (void)editor_.doc->undo().redo();
            }
        };
        add(std::move(redo_cmd));

        Command delete_cmd;
        delete_cmd.id = "app.delete";
        delete_cmd.label = "Delete Selection";
        delete_cmd.category = "Edit";
        // The bare editor keys carry no DECLARED shortcut: they bind on
        // the resolver's PANEL rung below (a declared chord would seed
        // the global rung through install_defaults, where it would
        // answer in every panel and fight the text rule).
        delete_cmd.enabled = [this] {
            return editor_.doc != nullptr &&
                   !editor_.selection_set().empty();
        };
        delete_cmd.execute = [this](std::string_view) { delete_selection(); };
        add(std::move(delete_cmd));

        // The group edit's trio. The chords bind on the PANEL rung
        // (like Del), so a focused text field keeps its own Ctrl+C/V -
        // the schematic's clipboard only answers while the Schematic
        // panel owns the keys.
        Command copy_cmd;
        copy_cmd.id = "app.copy";
        copy_cmd.label = "Copy";
        copy_cmd.category = "Edit";
        copy_cmd.enabled = [this] {
            return editor_.doc != nullptr &&
                   !editor_.selection_set().empty();
        };
        copy_cmd.execute = [this](std::string_view) {
            if (editor_.copy_selection()) {
                const auto& clip = editor_.clipboard;
                editor_.status("Copied " +
                               std::to_string(clip.parts.size() +
                                              clip.wires.size() +
                                              clip.junctions.size() +
                                              clip.labels.size()) +
                               " objects");
            }
        };
        add(std::move(copy_cmd));

        Command paste_cmd;
        paste_cmd.id = "app.paste";
        paste_cmd.label = "Paste";
        paste_cmd.category = "Edit";
        paste_cmd.enabled = [this] {
            return editor_.doc != nullptr && !editor_.clipboard.empty();
        };
        paste_cmd.execute = [this](std::string_view) {
            // The view center carries the paste: the clipboard's own
            // anchor rides it, so Ctrl+V lands the copy in sight (the
            // canvas's cursor-relative rule, parked where the eye is).
            const std::vector<editor::Selection> pasted =
                editor_.paste_clipboard(editor_.view.center);
            if (!pasted.empty()) {
                editor_.status("Pasted " + std::to_string(pasted.size()) +
                               " objects");
            }
        };
        add(std::move(paste_cmd));

        Command duplicate_cmd;
        duplicate_cmd.id = "app.duplicate";
        duplicate_cmd.label = "Duplicate";
        duplicate_cmd.category = "Edit";
        duplicate_cmd.enabled = [this] {
            return editor_.doc != nullptr &&
                   !editor_.selection_set().empty();
        };
        duplicate_cmd.execute = [this](std::string_view) {
            const std::vector<editor::Selection> pasted =
                editor_.duplicate_selection();
            if (!pasted.empty()) {
                editor_.status("Duplicated " +
                               std::to_string(pasted.size()) + " objects");
            }
        };
        add(std::move(duplicate_cmd));

        Command rotate_cw;
        rotate_cw.id = "app.rotate_cw";
        rotate_cw.label = "Rotate Clockwise";
        rotate_cw.category = "Edit";
        rotate_cw.enabled = [this] { return rotatable(); };
        rotate_cw.execute = [this](std::string_view) { rotate(90, "Rotate"); };
        add(std::move(rotate_cw));

        Command rotate_ccw;
        rotate_ccw.id = "app.rotate_ccw";
        rotate_ccw.label = "Rotate Counter-Clockwise";
        rotate_ccw.category = "Edit";
        rotate_ccw.enabled = [this] { return rotatable(); };
        rotate_ccw.execute = [this](std::string_view) {
            rotate(-90, "Rotate");
        };
        add(std::move(rotate_ccw));

        Command mirror_cmd;
        mirror_cmd.id = "app.mirror";
        mirror_cmd.label = "Mirror";
        mirror_cmd.category = "Edit";
        mirror_cmd.enabled = [this] { return rotatable(); };
        mirror_cmd.execute = [this](std::string_view) {
            if (editor_.tool == editor::Tool::Place) {
                editor_.ghost_mirror = !editor_.ghost_mirror;
                return;
            }
            const ws::circsim::Part* p = selected_part();
            if (p != nullptr) {
                editor_.transform_part(p->id, p->rot, !p->mirror, "Mirror");
            }
        };
        add(std::move(mirror_cmd));

        // Arrange: align / distribute the working set. Enabled when the
        // set has enough arrangeable members (2 to align, 3 to
        // distribute); each lands as ONE undo step with the attached
        // wires re-routed (Editor::align_selection). No declared
        // chords: the bare keys are the canvas's, and the palette +
        // menu reach every one.
        {
            struct AlignRow {
                const char* id;
                const char* label;
                editor::Editor::AlignMode mode;
            };
            static constexpr AlignRow kAlign[] = {
                {"arrange.align_left", "Align Left",
                 editor::Editor::AlignMode::Left},
                {"arrange.align_hcenter", "Align Horizontal Centers",
                 editor::Editor::AlignMode::HCenter},
                {"arrange.align_right", "Align Right",
                 editor::Editor::AlignMode::Right},
                {"arrange.align_top", "Align Top",
                 editor::Editor::AlignMode::Top},
                {"arrange.align_vcenter", "Align Vertical Centers",
                 editor::Editor::AlignMode::VCenter},
                {"arrange.align_bottom", "Align Bottom",
                 editor::Editor::AlignMode::Bottom},
            };
            for (const AlignRow& row : kAlign) {
                Command c;
                c.id = row.id;
                c.label = row.label;
                c.category = "Arrange";
                c.enabled = [this] {
                    return editor_.doc != nullptr &&
                           editor_.arrange_members().size() >= 2u;
                };
                c.execute = [this, mode = row.mode,
                             label = std::string(row.label)](
                                std::string_view) {
                    const std::size_t n = editor_.align_selection(mode);
                    editor_.status(n == 0u ? "Already aligned"
                                           : label + ": moved " +
                                                 std::to_string(n) +
                                                 " objects");
                };
                add(std::move(c));
            }
            struct DistRow {
                const char* id;
                const char* label;
                editor::Editor::DistributeAxis axis;
            };
            static constexpr DistRow kDist[] = {
                {"arrange.distribute_h", "Distribute Horizontally",
                 editor::Editor::DistributeAxis::Horizontal},
                {"arrange.distribute_v", "Distribute Vertically",
                 editor::Editor::DistributeAxis::Vertical},
            };
            for (const DistRow& row : kDist) {
                Command c;
                c.id = row.id;
                c.label = row.label;
                c.category = "Arrange";
                c.enabled = [this] {
                    return editor_.doc != nullptr &&
                           editor_.arrange_members().size() >= 3u;
                };
                c.execute = [this, axis = row.axis,
                             label = std::string(row.label)](
                                std::string_view) {
                    const std::size_t n = editor_.distribute_selection(axis);
                    editor_.status(n == 0u ? "Already evenly spaced"
                                           : label + ": moved " +
                                                 std::to_string(n) +
                                                 " objects");
                };
                add(std::move(c));
            }
        }

        Command wire_cmd;
        wire_cmd.id = "app.wire";
        wire_cmd.label = "Place Wire";
        wire_cmd.category = "Place";
        wire_cmd.enabled = [this] { return editor_.doc != nullptr; };
        wire_cmd.execute = [this](std::string_view) {
            editor_.tool = editor::Tool::Wire;
            editor_.wire_draft = editor::Editor::WireDraft{};
        };
        add(std::move(wire_cmd));

        Command label_cmd;
        label_cmd.id = "app.label";
        label_cmd.label = "Place Net Label";
        label_cmd.category = "Place";
        label_cmd.enabled = [this] { return editor_.doc != nullptr; };
        label_cmd.execute = [this](std::string_view) {
            editor_.tool = editor::Tool::Label;
            editor_.wire_draft = editor::Editor::WireDraft{};
        };
        add(std::move(label_cmd));

        Command probe_cmd;
        probe_cmd.id = "app.probe";
        probe_cmd.label = "Probe Tool";
        probe_cmd.category = "Place";
        probe_cmd.enabled = [this] { return editor_.doc != nullptr; };
        probe_cmd.execute = [this](std::string_view) {
            editor_.tool = editor::Tool::Probe;
            editor_.wire_draft = editor::Editor::WireDraft{};
        };
        add(std::move(probe_cmd));

        Command escape_cmd;
        escape_cmd.id = "app.escape";
        escape_cmd.label = "Cancel Tool";
        escape_cmd.category = "Place";
        escape_cmd.execute = [this](std::string_view) {
            editor::cancel_canvas_interaction(editor_);
        };
        add(std::move(escape_cmd));

        Command fit_cmd;
        fit_cmd.id = "view.fit";
        fit_cmd.label = "Zoom to Fit";
        fit_cmd.category = "View";
        fit_cmd.enabled = [this] { return editor_.schem() != nullptr; };
        fit_cmd.execute = [this](std::string_view) {
            const std::optional<ws::circsim::Bounds> b =
                editor_.content_bounds();
            if (b.has_value()) {
                editor_.view.fit(*b, 4.0);
            }
        };
        add(std::move(fit_cmd));

        Command show_origin_axes_cmd;
        show_origin_axes_cmd.id = "view.show_origin_axes";
        show_origin_axes_cmd.label = "Show Origin Axes";
        show_origin_axes_cmd.category = "View";
        show_origin_axes_cmd.enabled = [this] { return editor_.schem() != nullptr; };
        show_origin_axes_cmd.checked = [this] { return editor_.show_origin_axes; };
        show_origin_axes_cmd.execute = [this](std::string_view) {
            editor_.show_origin_axes = !editor_.show_origin_axes;
        };
        add(std::move(show_origin_axes_cmd));

        Command show_part_values_cmd;
        show_part_values_cmd.id = "view.show_part_values";
        show_part_values_cmd.label = "Show Part Values";
        show_part_values_cmd.category = "View";
        show_part_values_cmd.enabled = [this] { return editor_.schem() != nullptr; };
        show_part_values_cmd.checked = [this] { return editor_.show_part_values; };
        show_part_values_cmd.execute = [this](std::string_view) {
            editor_.show_part_values = !editor_.show_part_values;
        };
        add(std::move(show_part_values_cmd));

        // The look: the accent picker (a checked row per preset) and the
        // dark/light flip. Both write the USER settings layer, so the
        // choice survives a restart - until now the theme could only be
        // changed by hand-editing settings.json.
        for (const editor::style::AccentPreset& preset :
             editor::style::kAccentPresets) {
            Command accent_cmd;
            accent_cmd.id = "view.accent." + std::string(preset.key);
            accent_cmd.label = "Accent: " + std::string(preset.label);
            accent_cmd.category = "View";
            accent_cmd.checked = [this, key = std::string(preset.key)] {
                return editor::style::accent_preset(accent_key()).key == key;
            };
            accent_cmd.execute = [this,
                                  key = std::string(preset.key)](
                                     std::string_view) {
                (void)settings_->set(ws::settings::Layer::user,
                                     "editor.accent", key);
            };
            add(std::move(accent_cmd));
        }

        Command theme_cmd;
        theme_cmd.id = "view.toggle_theme";
        theme_cmd.label = "Toggle Light / Dark Theme";
        theme_cmd.category = "View";
        theme_cmd.execute = [this](std::string_view) {
            const auto read = settings_->get<std::string>("shell.theme");
            const bool light = read && read->value == "light";
            (void)settings_->set(ws::settings::Layer::user, "shell.theme",
                                 std::string{light ? "dark" : "light"});
        };
        add(std::move(theme_cmd));

        Command erc_cmd;
        erc_cmd.id = "circuit.erc";
        erc_cmd.label = "Run ERC Check";
        erc_cmd.category = "Circuit";
        erc_cmd.enabled = [this] { return editor_.schem() != nullptr; };
        erc_cmd.execute = [this](std::string_view) {
            editor_.run_erc();
            update_problems_tab();
            editor_.status(editor_.problems.has &&
                                   !editor_.problems.diags.empty()
                               ? editor_.problems.header +
                                     " - F8 walks them"
                               : editor_.problems.header);
        };
        add(std::move(erc_cmd));

        // The live edit loop's toggle (the Results header's Auto checkbox
        // and this menu item ride the one write path, set_auto_run). A
        // CHECKED command: the registry's checked predicate drives the
        // menu item's tick, so the checkbox and the menu can never
        // disagree about which state the session is in.
        Command auto_cmd;
        auto_cmd.id = "circuit.auto_run";
        auto_cmd.label = "Auto-Run Simulation";
        auto_cmd.category = "Circuit";
        auto_cmd.checked = [this] { return editor_.live.enabled; };
        auto_cmd.execute = [this](std::string_view) {
            set_auto_run(!editor_.live.enabled);
            editor_.status(editor_.live.enabled
                               ? "Auto-run on: edits re-run when they settle"
                               : "Auto-run off: Run is manual again");
        };
        add(std::move(auto_cmd));

        // The queued re-run's eject: drops the pending run (the edit
        // that armed it stays - the NEXT run is simply the next edit's)
        // without disarming auto. The in-flight run is not this
        // command's to touch - the status bar's Cancel owns that (it is
        // cooperative, the solver's stop flag, not a queue edit).
        Command discard_cmd;
        discard_cmd.id = "circuit.discard_pending";
        discard_cmd.label = "Discard Pending Run";
        discard_cmd.category = "Circuit";
        discard_cmd.enabled = [this] { return editor_.live.pending; };
        discard_cmd.execute = [this](std::string_view) {
            if (editor_.live.discard_pending()) {
                editor_.status("Pending auto-run discarded - Auto stays "
                               "on for the next edit");
            }
        };
        add(std::move(discard_cmd));

        // The sound effects' toggle (Circuit menu > Sound Effects, a
        // CHECKED command like Auto-Run's). Off by default - a quiet
        // editor is the default editor - and the toggle is a
        // preference, never a diagnostic: on a machine with no audio
        // device the host already warned once at setup, the toggle
        // still flips (it persists, and the next machine honors it).
        Command sound_cmd;
        sound_cmd.id = "circuit.sound";
        sound_cmd.label = "Sound Effects";
        sound_cmd.category = "Circuit";
        sound_cmd.checked = [this] { return editor_.sound.enabled; };
        sound_cmd.execute = [this](std::string_view) {
            set_sound(!editor_.sound.enabled);
            editor_.status(editor_.sound.enabled
                               ? (sound_.ready()
                                      ? "Sound effects on"
                                      : "Sound effects on (no audio "
                                        "device - running silent)")
                               : "Sound effects off");
        };
        add(std::move(sound_cmd));

        // The volume ladder: three chords beside the toggle so the
        // user never opens settings.json to be quieter. The write is
        // set_sound_volume's one path (persist + no mirror to hold -
        // the host reads the setting live at every play).
        Command vol_low_cmd;
        vol_low_cmd.id = "circuit.sound_volume_low";
        vol_low_cmd.label = "Sound Volume: Low";
        vol_low_cmd.category = "Circuit";
        vol_low_cmd.checked = [this] {
            return sound_volume() < 0.34;
        };
        vol_low_cmd.execute = [this](std::string_view) {
            set_sound_volume(0.15);
            editor_.status("Sound volume low (15%)");
        };
        add(std::move(vol_low_cmd));

        Command vol_med_cmd;
        vol_med_cmd.id = "circuit.sound_volume_medium";
        vol_med_cmd.label = "Sound Volume: Medium";
        vol_med_cmd.category = "Circuit";
        vol_med_cmd.checked = [this] {
            return sound_volume() >= 0.34 && sound_volume() <= 0.67;
        };
        vol_med_cmd.execute = [this](std::string_view) {
            set_sound_volume(0.7);
            editor_.status("Sound volume medium (70%)");
        };
        add(std::move(vol_med_cmd));

        Command vol_high_cmd;
        vol_high_cmd.id = "circuit.sound_volume_high";
        vol_high_cmd.label = "Sound Volume: High";
        vol_high_cmd.category = "Circuit";
        vol_high_cmd.checked = [this] {
            return sound_volume() > 0.67;
        };
        vol_high_cmd.execute = [this](std::string_view) {
            set_sound_volume(1.0);
            editor_.status("Sound volume high (100%)");
        };
        add(std::move(vol_high_cmd));

        // The problems walk's pair (F8 / Shift+F8, the IDE-standard
        // next/previous finding). The declared chords seed the GLOBAL
        // rung through install_defaults, so they answer in every
        // panel - and the resolver's text rule keeps both out of a
        // focused field (a bare and a shift-only chord never fire
        // from below the text_editing rung), which is the chord
        // loop's own text_field_focused respect. The act is the
        // panel's step_problem: the same walk Prev/Next and a row
        // click ride, so the chords cannot drift from the buttons.
        Command next_finding;
        next_finding.id = "problems.next";
        next_finding.label = "Next Finding";
        next_finding.category = "View";
        next_finding.shortcut = {kF8, Mod::none};
        next_finding.enabled = [this] {
            return editor::problems_any_visible(editor_);
        };
        next_finding.execute = [this](std::string_view) {
            (void)editor::step_problem(editor_, true);
        };
        add(std::move(next_finding));

        Command prev_finding;
        prev_finding.id = "problems.previous";
        prev_finding.label = "Previous Finding";
        prev_finding.category = "View";
        prev_finding.shortcut = {kF8, Mod::shift};
        prev_finding.enabled = [this] {
            return editor::problems_any_visible(editor_);
        };
        prev_finding.execute = [this](std::string_view) {
            (void)editor::step_problem(editor_, false);
        };
        add(std::move(prev_finding));

        Command netlist_cmd;
        netlist_cmd.id = "circuit.netlist";
        netlist_cmd.label = "Show Netlist";
        netlist_cmd.category = "Circuit";
        netlist_cmd.enabled = [this] { return editor_.schem() != nullptr; };
        netlist_cmd.execute = [this](std::string_view) {
            editor_.refresh_netlist();
            if (!shell_->panel_host().is_open("netlist")) {
                (void)shell_->panel_host().open(shell_->panels(), "netlist");
            }
        };
        add(std::move(netlist_cmd));

        Command run_cmd;
        run_cmd.id = "circuit.run";
        run_cmd.label = "Simulate";
        run_cmd.category = "Circuit";
        run_cmd.shortcut = {ws::input::keys::kEnter, Mod::control};
        run_cmd.enabled = [this] {
            return editor_.schem() != nullptr && !run_job_.busy();
        };
        run_cmd.execute = [this](std::string_view) { submit_run(); };
        add(std::move(run_cmd));

        Command results_cmd;
        results_cmd.id = "circuit.results";
        results_cmd.label = "Show Results";
        results_cmd.category = "Circuit";
        results_cmd.enabled = [this] { return editor_.doc != nullptr; };
        results_cmd.execute = [this](std::string_view) {
            if (!shell_->panel_host().is_open("results")) {
                (void)shell_->panel_host().open(shell_->panels(), "results");
            }
        };
        add(std::move(results_cmd));

        Command csv_cmd;
        csv_cmd.id = "circuit.export_csv";
        csv_cmd.label = "Export Results CSV";
        csv_cmd.category = "Circuit";
        csv_cmd.enabled = [this] { return editor_.results.has; };
        csv_cmd.execute = [this](std::string_view) { export_run(false); };
        add(std::move(csv_cmd));

        Command json_cmd;
        json_cmd.id = "circuit.export_json";
        json_cmd.label = "Export Results JSON";
        json_cmd.category = "Circuit";
        json_cmd.enabled = [this] { return editor_.results.has; };
        json_cmd.execute = [this](std::string_view) { export_run(true); };
        add(std::move(json_cmd));

        // The schematic's own picture: the same raster the CLI's png
        // subcommand serves (ws::circsim::render_schematic_png - one
        // composition, four surfaces), written beside the document
        // under the results exports' own stem rule. Synchronous on
        // the ui thread by the same discipline as run_erc and
        // export_run: the simulate job owns a snapshot, so the live
        // schematic is only ever read here.
        Command png_cmd;
        png_cmd.id = "circuit.export_png";
        png_cmd.label = "Export PNG";
        png_cmd.category = "Circuit";
        png_cmd.enabled = [this] { return editor_.schem() != nullptr; };
        png_cmd.execute = [this](std::string_view) { export_png(); };
        add(std::move(png_cmd));

        Command about_cmd;
        about_cmd.id = "app.about";
        about_cmd.label = "About circsim editor";
        about_cmd.category = "Help";
        about_cmd.shortcut = {kF1, Mod::none};
        about_cmd.execute = [this](std::string_view) {
            // The message rides the editor's toast pair, whose
            // toast_text_ deque gives every toast its own stable
            // bytes (editor.hpp's borrowed-bytes contract): a second
            // About inside the first toast's life re-points nothing -
            // the app-owned about_text_ this replaced could be
            // reassigned under a still-live toast, dangling its
            // message.
            editor_.toast(
                "circsim editor - the ws::circsim stage-3 schematic "
                "editor over ws::ui::shell - panel keys (R rotate, M "
                "mirror, W wire, L label, P probe, F fit, Del, "
                "Ctrl+C/V/D copy/paste/duplicate) answer one frame "
                "after a text field gives the keyboard back: leave the "
                "field, then press",
                gui::ToastSeverity::info);
        };
        add(std::move(about_cmd));

        // The declared chords seed the GLOBAL rung (the control-carrying
        // set - undo/redo/run/about); the editor's bare keys bind on
        // the PANEL rung, where they answer only while the Schematic
        // panel is active and never inside a focused field.
        (void)resolver_.install_defaults(commands_,
                                         ws::app::KeyContext::global);
        // The redo alias: Ctrl+Shift+Z answers wherever Ctrl+Y does
        // (install_defaults seeded only the declared chord; a second
        // binding on the same command is the alias, not a conflict).
        (void)resolver_.bind({kKeyZ, Mod::control | Mod::shift}, "app.redo",
                             ws::app::KeyContext::global);
        const auto panel = [this](int key, const char* id) {
            (void)resolver_.bind({key, ws::app::Mod::none}, id,
                                 ws::app::KeyContext::panel);
        };
        panel(kKeyR, "app.rotate_cw");
        panel(ws::input::keys::kDelete, "app.delete");
        panel(kKeyM, "app.mirror");
        panel(kKeyW, "app.wire");
        panel(kKeyL, "app.label");
        panel(kKeyP, "app.probe");
        panel(kKeyF, "view.fit");
        panel(ws::input::keys::kEscape, "app.escape");
        // The clipboard trio carries control (the standard chords),
        // still on the PANEL rung: a focused text field keeps its own
        // copy/paste, the schematic's answers only while the canvas
        // owns the keys.
        (void)resolver_.bind({kKeyC, ws::app::Mod::control}, "app.copy",
                             ws::app::KeyContext::panel);
        (void)resolver_.bind({kKeyV, ws::app::Mod::control}, "app.paste",
                             ws::app::KeyContext::panel);
        (void)resolver_.bind({kKeyD, ws::app::Mod::control}, "app.duplicate",
                             ws::app::KeyContext::panel);
        // Shift+R (rotate ccw) carries shift, which the text rule lets
        // through at the panel rung only when no field is focused -
        // correct: it is not a typing key.
        (void)resolver_.bind({kKeyR, ws::app::Mod::shift}, "app.rotate_ccw",
                             ws::app::KeyContext::panel);
    }

    // --- the command bodies ---------------------------------------------------

    [[nodiscard]] const ws::circsim::Part* selected_part() const {
        if (editor_.doc == nullptr || editor_.schem() == nullptr ||
            editor_.sel.kind != editor::Selection::Kind::Part) {
            return nullptr;
        }
        return editor_.schem()->find_part(editor_.sel.id);
    }

    [[nodiscard]] bool rotatable() const {
        if (editor_.doc == nullptr) {
            return false;
        }
        return editor_.tool == editor::Tool::Place ||
               selected_part() != nullptr;
    }

    void rotate(int degrees, const char* name) {
        if (editor_.tool == editor::Tool::Place) {
            editor_.ghost_rot =
                ((editor_.ghost_rot + degrees) % 360 + 360) % 360;
            return;
        }
        const ws::circsim::Part* p = selected_part();
        if (p != nullptr) {
            const int rot = ((p->rot + degrees) % 360 + 360) % 360;
            editor_.transform_part(p->id, rot, p->mirror, name);
        }
    }

    void delete_selection() {
        if (editor_.doc == nullptr || editor_.schem() == nullptr) {
            return;
        }
        // The working set as ONE undo step: the box's own payoff. A
        // lone anchor keeps the single-entity path it always had (the
        // junction rule - a lone junction dies through its first wire
        // - lives there).
        const std::vector<editor::Selection> set =
            editor_.selection_set();
        if (set.size() > 1) {
            std::vector<std::uint32_t> parts;
            std::vector<std::uint32_t> wires;
            std::vector<std::uint32_t> labels;
            for (const editor::Selection& m : set) {
                switch (m.kind) {
                    case editor::Selection::Kind::Part:
                        parts.push_back(m.id);
                        break;
                    case editor::Selection::Kind::Wire:
                        wires.push_back(m.id);
                        break;
                    case editor::Selection::Kind::Label:
                        labels.push_back(m.id);
                        break;
                    case editor::Selection::Kind::Junction:
                    case editor::Selection::Kind::None:
                        break;  // a junction dies with its wires
                }
            }
            if (editor::push_delete_set(*editor_.doc, parts, wires,
                                        labels)) {
                editor_.sel.clear();
                editor_.multi.clear();
            }
            return;
        }
        switch (editor_.sel.kind) {
            case editor::Selection::Kind::Part:
                editor::push_delete_part(*editor_.doc, editor_.sel.id);
                break;
            case editor::Selection::Kind::Wire:
                editor::push_delete_wire(*editor_.doc, editor_.sel.id);
                break;
            case editor::Selection::Kind::Label:
                editor::push_delete_label(*editor_.doc, editor_.sel.id);
                break;
            case editor::Selection::Kind::Junction:
                // A junction delete is the first wire through it (the
                // properties panel's rule - a lone junction is nothing).
                // Find the id first: the command mutates the deque the
                // walk would still be holding.
                {
                    std::optional<std::uint32_t> through;
                    for (const ws::circsim::Wire& w :
                         editor_.schem()->wires()) {
                        const ws::circsim::JunctionRef* a =
                            std::get_if<ws::circsim::JunctionRef>(&w.a);
                        const ws::circsim::JunctionRef* b =
                            std::get_if<ws::circsim::JunctionRef>(&w.b);
                        if ((a != nullptr && a->junction == editor_.sel.id) ||
                            (b != nullptr && b->junction == editor_.sel.id)) {
                            through = w.id;
                            break;
                        }
                    }
                    if (through.has_value()) {
                        editor::push_delete_wire(*editor_.doc, *through);
                    }
                }
                break;
            case editor::Selection::Kind::None:
                return;
        }
        editor_.sel.clear();
        editor_.multi.clear();
    }

    // --- the simulate job -------------------------------------------------------

    void submit_run() {
        if (run_job_.busy() || editor_.doc == nullptr) {
            return;
        }
        // The job owns a snapshot (the schematic and the symbol table
        // are value types; the run never sees the live document).
        ws::circsim::Schematic schem = editor_.doc->schem;
        ws::circsim::SymbolLibrary lib = editor_.library;
        // The version THIS run was submitted against - the staleness
        // stamp the delivery must answer with. Reading the schematic's
        // version at delivery instead would bless every edit that
        // landed while the job was in flight: a run against a
        // schematic the user has already moved on from would show as
        // fresh. The snapshot rides the job's completion, so it is the
        // version the results and the Problems header both key to.
        const std::uint64_t submitted = editor_.schem()->version();
        // WHICH document it was submitted for. The version above is a
        // per-instance counter (two documents share one all the time), so
        // it cannot say whether the delivery still has a home - the
        // document's serial can.
        const std::uint64_t doc_serial = editor_.doc->serial();
        run_doc_serial_ = doc_serial;
        run_progress_.reset();
        ws::jobs::JobCallbacks<ws::circsim::RunOutcome> callbacks =
            run_progress_.callbacks<ws::circsim::RunOutcome>();
        callbacks.on_complete =
            [this, submitted, doc_serial](
                ws::jobs::JobHandle<ws::circsim::RunOutcome> handle) {
                deliver_run(handle.take(), submitted, doc_serial);
            };
        ws::jobs::JobOptions options;
        options.group = doc_serial;  // cancel_group-able per document
        run_job_ = jobs_.submit<ws::circsim::RunOutcome>(
            [schem = std::move(schem),
             lib = std::move(lib)](ws::jobs::JobContext& ctx)
                -> ws::core::Result<ws::circsim::RunOutcome> {
                // The job's cancel flag reaches the solver: the status
                // bar's Cancel stops the .tran march at its next accepted
                // step (and the run between step points / analyses).
                ws::spice::RunSettings settings;
                const ws::jobs::CancelToken token = ctx.token();
                settings.should_stop = [token] { return token.cancelled(); };
                // Progress is the .tran's now/tstop. Throttled to 0.5%
                // steps: the march can accept 1e5+ steps and the bar
                // cannot show finer than that anyway. (A deck with
                // several .tran cards sweeps the bar once per card.)
                settings.on_tran_progress =
                    [&ctx, last = -1.0f](double now, double tstop) mutable {
                        if (!(tstop > 0.0)) {
                            return;
                        }
                        const float f = static_cast<float>(
                            std::clamp(now / tstop, 0.0, 1.0));
                        if (f - last >= 0.005f || f >= 1.0f) {
                            last = f;
                            ctx.report_progress(f);
                        }
                    };
                ws::circsim::RunOutcome r = ws::circsim::run_schematic(
                    schem, nullptr, {}, &lib, &settings);
                if (r.cancelled) {
                    return ws::jobs::fail(ws::jobs::JobError::cancelled);
                }
                return r;
            },
            ws::jobs::Priority::normal, options, std::move(callbacks));
    }

    void deliver_run(ws::core::Result<ws::circsim::RunOutcome> result,
                     std::uint64_t submitted_version,
                     std::uint64_t doc_serial) {
        // Does the document this run was FOR still own the editor? A
        // switch or a close in flight means the results have no home: the
        // Results cache is per active document, and the run's nets/back-map
        // are only meaningful against the schematic they were built from.
        const bool same_doc =
            editor_.doc != nullptr && editor_.doc->serial() == doc_serial;
        if (!result.has_value()) {
            if (!same_doc) {
                return;
            }
            const ws::core::Error& err = result.error();
            if (std::string_view{err.category} == "jobs" &&
                err.code == static_cast<std::int32_t>(
                                ws::jobs::JobError::cancelled)) {
                // Cancel leaves the last successful answer available;
                // unlike a failed replacement, it does not claim the
                // circuit failed to solve.
                editor_.status("Simulation cancelled");
            } else {
                editor_.invalidate_results();
                // The job itself failed (the map never ran): the low
                // buzz answers THIS, and the error toast's own ding
                // rides toast() - two different failures, two
                // different cues, never both for one moment.
                if (editor_.sound.enabled && editor_.sound.run_failed() &&
                    editor_.play_sound) {
                    editor_.play_sound(
                        static_cast<int>(editor::SoundCue::run_failed));
                }
                editor_.toast("Simulation job failed: " + err.message,
                              gui::ToastSeverity::error);
            }
            return;
        }
        if (!same_doc) {
            return;
        }
        ws::circsim::RunOutcome& outcome = *result;
        // The problems carry both halves of a failure: the net diags
        // plus the mapped run error (run_schematic's own contract).
        // The run's net build and back-map go to BOTH caches: the
        // Problems panel's locate seam reads its copy, and the
        // Results cache keeps the originals the canvas paints from
        // (wire voltages, the LED glow) - an ERC pass can replace the
        // Problems copy without ever dimming the canvas.
        editor_.problems.nets = outcome.nets;
        editor_.problems.nets_valid = true;
        editor_.problems.map = outcome.map;
        editor_.problems.map_valid = true;
        const std::size_t count = outcome.problems.size();
        // The delivery's sound half, one cue for the whole delivery:
        // the chime when the run CARRIED results (the loop's
        // convergence step, "the numbers are on screen"), the buzz
        // when it ran but produced none (the netlist never solved).
        // The chime's cooldown (0.8s) keeps a fast converging loop
        // polite - run after run reads as a chime per second, not a
        // chime per run.
        if (editor_.sound.enabled && editor_.play_sound) {
            if (outcome.run.has_value()) {
                if (editor_.sound.run_done()) {
                    editor_.play_sound(
                        static_cast<int>(editor::SoundCue::run_done));
                }
            } else if (editor_.sound.run_failed()) {
                editor_.play_sound(
                    static_cast<int>(editor::SoundCue::run_failed));
            }
        }
        editor_.refresh_problems(
            true, std::move(outcome.problems),
            outcome.run.has_value() ? "run" : "run (failed)",
            submitted_version);
        if (outcome.run.has_value()) {
            // The Results panel's half of the delivery: the run itself
            // (tables + measurements) keyed to the version it was
            // SUBMITTED against - the snapshot the job carried, not
            // the live document's version (an edit that landed mid-run
            // must leave the result stale) - the view reset to the
            // first table, and the panel opened - the simulate act
            // ends with the waveforms on screen.
            editor_.results.has = true;
            editor_.results.version = submitted_version;
            editor_.results.run = std::move(*outcome.run);
            // The canvas's own half: the run's net build and back-map
            // (the originals - the Problems cache holds its copy).
            editor_.results.nets = std::move(outcome.nets);
            editor_.results.map = std::move(outcome.map);
            editor_.playback = editor::Playback{};
            editor_.transport_scrub = false;
            editor_.results_scrub = false;  // the row's drag dies with the run
            // The park rides the sweep table's OWN axis (seconds for a
            // .tran, the swept source's end value for a .dc) - the
            // settled state, the reading an .op user means by "the
            // answer". One press plays the whole sweep across the
            // canvas.
            if (const ws::spice::Table* sweep =
                    editor_.canvas_sweep_table();
                sweep != nullptr) {
                const std::span<const double> axis =
                    ws::circsim::overlay_sweep_axis(*sweep);
                if (!axis.empty()) {
                    editor_.playback.t = axis.back();
                }
            }
            editor_.results.table = 0;
            // Every delivery resets the per-run state in ONE call: a new
            // run_id (the frame-budget caches' key), and the visible set,
            // view, gesture, markers and hover of the run it replaces.
            editor_.results.begin_delivery();
            if (!shell_->panel_host().is_open("results")) {
                (void)shell_->panel_host().open(shell_->panels(), "results");
            }

            std::size_t rows = 0;
            for (const ws::spice::Table& t : editor_.results.run.results.tables) {
                rows += t.row_count();
            }
            char summary[192];
            std::snprintf(summary, sizeof summary,
                          "Simulation finished: %zu table%s, %zu row%s, %zu "
                          "measurement%s, %zu fourier%s",
                          editor_.results.run.results.tables.size(),
                          editor_.results.run.results.tables.size() == 1
                              ? ""
                              : "s",
                          rows, rows == 1 ? "" : "s",
                          editor_.results.run.measurements.size(),
                          editor_.results.run.measurements.size() == 1
                              ? ""
                              : "s",
                          editor_.results.run.fouriers.size(),
                          editor_.results.run.fouriers.size() == 1 ? "" : "s");
            editor_.toast(summary, gui::ToastSeverity::info);
            update_problems_tab();
            editor_.status(count == 0 ? summary
                                      : editor_.problems.header +
                                            " - F8 walks them");
        } else {
            // Problems above belong to this failed attempt; the previous
            // run's numbers and canvas overlay do not.
            editor_.invalidate_results();
            editor_.toast("Simulation failed: " +
                              outcome.run.error().message,
                          gui::ToastSeverity::error);
            update_problems_tab();
            editor_.status(editor_.problems.header + " - F8 walks them");
        }
        // The live loop's convergence step: an edit (or a burst) that
        // landed while THIS run was in flight re-submits now - the
        // delivery is the one moment a re-run is safe (the worker is
        // free, the results are on screen, and the pending flag names
        // the newest edit the last run could not have seen). Deliberate
        // AFTER the delivery's whole body: the results panel's state and
        // the toast land first, so the re-run replaces them as its own
        // delivery in turn. A failed run re-runs all the same - the
        // edit that landed mid-flight is usually exactly the fix.
        if (editor_.live.delivered()) {
            submit_run();
        }
    }

    // --- the export (the Results panel's buttons and the Circuit menu) ---

    [[nodiscard]] editor::ExportContext export_context(bool results) const {
        editor::ExportContext context;
        if (editor_.doc == nullptr) {
            return context;
        }
        context.document_serial = editor_.doc->serial();
        context.results = results && editor_.results.has;
        if (results) {
            context.run_id = editor_.results.run_id;
            context.table = editor_.results.table;
        }
        return context;
    }

    void deliver_export(ws::core::Result<editor::ExportDelivery> done,
                        const std::string& success_label) {
        if (!done.has_value()) {
            editor_.toast("Export failed: " + done.error().message,
                          gui::ToastSeverity::error);
            return;
        }
        if (done->disposition == editor::ExportDisposition::written) {
            editor_.toast(success_label + " exported to " + done->path,
                          gui::ToastSeverity::info);
        }
        // A dismissed picker and a stale completion both answer silently:
        // neither wrote anything, and neither is an export failure.
    }

    void start_export(editor::ExportRequest request) {
        // UnavailableFileDialogs is the non-desktop "no service" answer, not
        // a reason to remove the historical direct export on those hosts.
        const bool no_dialogs =
            dialogs_service_ == nullptr ||
            dynamic_cast<ws::platform::UnavailableFileDialogs*>(
                dialogs_service_) != nullptr;
        if (no_dialogs) {
            deliver_export(
                editor::write_export_fallback(
                    doc_fs(), request,
                    export_context(request.context.results)),
                request.success_label);
            return;
        }

        // Only the blocking picker runs on the worker. The request owns the
        // already-rendered bytes; its completion and the fs write land on the
        // job system's drain thread, outside the gui frame.
        ws::platform::FileDialogOptions options = request.dialog;
        ws::platform::FileDialogs* const dialogs = dialogs_service_;
        ws::jobs::JobCallbacks<std::optional<std::string>> callbacks;
        callbacks.on_complete =
            [this, request = std::move(request)](
                ws::jobs::JobHandle<std::optional<std::string>> handle) {
                deliver_export(
                    editor::finish_export(
                        doc_fs(), request,
                        export_context(request.context.results), handle.take()),
                    request.success_label);
            };
        (void)jobs_.submit<std::optional<std::string>>(
            [dialogs, options = std::move(options)](ws::jobs::JobContext&)
                -> ws::core::Result<std::optional<std::string>> {
                return dialogs->save_file(options);
            },
            ws::jobs::Priority::normal, {}, std::move(callbacks));
    }

    // The path policy: the document's stem with the new extension,
    // beside the schematic it came from; an untitled document exports
    // to the working directory. That deterministic path seeds the picker
    // and remains the fallback. The body is snapshotted before picking.
    void export_run(bool json) {
        if (!editor_.results.has || editor_.doc == nullptr) {
            return;
        }
        const std::string extension = json ? "json" : "csv";
        const std::string path =
            editor::export_stem(editor_.doc->path(), "circsim-results") +
            "." + extension;
        std::string body =
            json ? ws::circsim::results_json(editor_.results.run)
                 : ws::spice::results_csv(editor_.results.run.results);
        editor::ExportRequest request = editor::make_export_request(
            export_context(true), std::move(body), path,
            json ? "export results JSON" : "export results CSV",
            json ? "JSON files" : "CSV files", extension, "Results");
        request.context.table = editor::ExportContext::kWholeRun;
        start_export(std::move(request));
    }

    // E3's scoped exports. The results' path stem is the same rule as
    // export_run's (beside the document, or the working directory for
    // an untitled one), so a table CSV and its run's CSV sit together
    // and never overwrite each other.
    [[nodiscard]] std::string results_stem() const {
        return editor::export_stem(editor_.doc->path(), "circsim-results");
    }

    // The SHOWN table only (the button beside the selector that picks
    // it): one CSV, that table's columns, named by its position in the
    // run so several tables export to several readable files.
    void export_table_csv() {
        if (!editor_.results.has || editor_.doc == nullptr) {
            return;
        }
        const ws::spice::Results& res = editor_.results.run.results;
        if (editor_.results.table >= res.tables.size()) {
            return;
        }
        const std::string path =
            results_stem() + "-" +
            std::to_string(editor_.results.table + 1u) + ".csv";
        std::string body = ws::spice::table_csv(
            res.tables[editor_.results.table]);
        start_export(editor::make_export_request(
            export_context(true), std::move(body), path, "export table CSV",
            "CSV files", "csv", "Table"));
    }

    // The plot as a PNG (E3): the shown table's visible series through
    // the headless renderer, the same stem family with the table's
    // own suffix.
    void export_plot_png() {
        if (!editor_.results.has || editor_.doc == nullptr) {
            return;
        }
        const ws::spice::Results& res = editor_.results.run.results;
        if (editor_.results.table >= res.tables.size()) {
            return;
        }
        const ws::spice::Table& t =
            res.tables[editor_.results.table];
        const std::size_t x_index =
            t.sweep_axes.empty()
                ? 0u
                : std::min(t.step_axes, t.sweep_axes.size() - 1u);
        const char* x_name =
            !t.sweep_names.empty() && x_index < t.sweep_names.size() &&
                    !t.sweep_names[x_index].empty()
                ? t.sweep_names[x_index].c_str()
                : "sample";
        std::string png = editor::render_plot_png(
            t,
            editor_.results.visible.size() == t.signals.size()
                ? editor_.results.visible.data()
                : nullptr,
            x_name, editor_.results.markers.data(),
            editor_.results.markers.size());
        const std::string path =
            results_stem() + "-" +
            std::to_string(editor_.results.table + 1u) + ".png";
        start_export(editor::make_export_request(
            export_context(true), std::move(png), path, "export plot PNG",
            "PNG images", "png", "Plot"));
    }

    // The schematic as a PNG: the toolbar's Export PNG button and the
    // Circuit menu's row ride this. The same stem rule as the results
    // exports, rendered before the picker so edits made while it is open
    // cannot change the bytes being written.
    void export_png() {
        if (editor_.schem() == nullptr || editor_.doc == nullptr) {
            return;
        }
        const std::string path =
            editor::export_stem(editor_.doc->path(), "circsim-schematic") +
            ".png";
        std::string png = ws::circsim::render_schematic_png(
            *editor_.schem(), &editor_.library, ws::circsim::PngOptions{});
        start_export(editor::make_export_request(
            export_context(false), std::move(png), path,
            "export schematic PNG", "PNG images", "png", "Schematic"));
    }

    [[nodiscard]] std::vector<shell::AppShell::StatusJob> status_jobs() {
        std::vector<shell::AppShell::StatusJob> jobs;
        if (run_job_.busy()) {
            shell::AppShell::StatusJob row;
            row.label = "simulate";
            row.fraction = [this] { return run_progress_.fraction(); };
            row.message = [] { return "running"; };
            row.cancel = [this] { run_job_.request_cancel(); };
            jobs.push_back(std::move(row));
        }
        return jobs;
    }

    // The Problems tab's badge + the status line's tail: the count the
    // last check answered, spelled where the user looks. The tab title
    // carries it ("Problems (2)"), the status line's own tail names the
    // walk's chord so the bar alone says where the warnings live.
    void update_problems_tab() {
        if (shell_ == nullptr) {
            return;
        }
        const char* id = "problems";
        std::string title = "Problems";
        std::size_t count = 0;
        if (editor_.problems.has) {
            count = editor_.problems.diags.size();
        }
        if (count > 0) {
            title += " (" + std::to_string(count) + ")";
        }
        (void)shell_->panel_host().retitle(id, std::move(title));
        problems_count_ = count;
    }

    std::size_t problems_count_ = 0;

    // --- the active-document watch ------------------------------------------------

    void watch_active_document(bool force) {
        shell::DocumentManager& docs = shell_->documents();
        const int at = docs.active_index();
        if (!force && at == watched_index_ && docs.count() == watched_count_) {
            return;
        }
        watched_index_ = at;
        watched_count_ = docs.count();

        // The old document's listener comes off first (the stack
        // outlives the watch, never the reverse).
        if (editor_.doc != nullptr && undo_listener_ != 0) {
            (void)editor_.doc->undo().remove_listener(undo_listener_);
            undo_listener_ = 0;
        }
        editor_.doc =
            dynamic_cast<editor::SchematicDocument*>(docs.active());
        editor_.document_changed();
        // A run in flight for a document that is no longer active has
        // nowhere to land (the Results cache was just reset): stop it
        // instead of burning a worker on numbers nobody can see.
        if (run_job_.busy() &&
            (editor_.doc == nullptr ||
             editor_.doc->serial() != run_doc_serial_)) {
            run_job_.request_cancel();
        }
        if (editor_.doc != nullptr) {
            const auto listener = editor_.doc->undo().add_listener([this] {
                // An undo/redo landing (or any edit) reloads the
                // Properties field rows next frame.
                editor_.bump_edit_epoch();
                // ...and arms the live loop's countdown. One listener,
                // every edit: a push (an edit), an undo (an edit riding
                // the same contract - the run that lands after it must
                // reflect the undone drawing), a redo (the same). The
                // busy answer rides the app's own run_job_ - the one
                // flight it ever tracks.
                editor_.live.edited(run_job_.busy());
                // ...and the edit tick rides the same single listener
                // (one sound per edit, whatever edit it is). The cue's
                // own cooldown collapses a burst of drag commits -
                // the tick answers "something landed", not "how many".
                if (editor_.sound.enabled && editor_.sound.edited() &&
                    editor_.play_sound) {
                    editor_.play_sound(
                        static_cast<int>(editor::SoundCue::edit));
                }
            });
            if (listener.has_value()) {
                undo_listener_ = *listener;
            }
        }
    }

    // --- the chord loop -------------------------------------------------------------

    void resolve_chords(const ws::input::InputFrame& frame) {
        if (shell_->palette_open) {
            return;  // the palette owns the keys while it is open
        }
        ws::app::Mod mods = ws::app::Mod::none;
        if (frame.key_down[ws::input::keys::kLeftShift] ||
            frame.key_down[ws::input::keys::kRightShift]) {
            mods = mods | ws::app::Mod::shift;
        }
        if (frame.key_down[ws::input::keys::kLeftControl] ||
            frame.key_down[ws::input::keys::kRightControl]) {
            mods = mods | ws::app::Mod::control;
        }
        if (frame.key_down[ws::input::keys::kLeftAlt] ||
            frame.key_down[ws::input::keys::kRightAlt]) {
            mods = mods | ws::app::Mod::alt;
        }
        if (frame.key_down[kLeftSuper] || frame.key_down[kRightSuper]) {
            mods = mods | ws::app::Mod::super_key;
        }
        static constexpr int kModifierKeys[] = {
            ws::input::keys::kLeftShift,   ws::input::keys::kRightShift,
            ws::input::keys::kLeftControl, ws::input::keys::kRightControl,
            ws::input::keys::kLeftAlt,     ws::input::keys::kRightAlt,
            kLeftSuper,                    kRightSuper,
        };
        // The text_editing rung while a Properties field held the
        // keyboard last frame (the panel sets the flag as it draws):
        // the resolver's text rule keeps the bare panel keys out of
        // the field while the control chords still answer.
        const ws::app::KeyContext rung =
            editor_.text_field_focused
                ? ws::app::KeyContext::text_editing
                : shell_->key_context();
        for (int key = 0; key < ws::input::InputFrame::kMaxKeys; ++key) {
            if (!frame.key_pressed[static_cast<std::size_t>(key)]) {
                continue;
            }
            bool is_modifier = false;
            for (const int mod_key : kModifierKeys) {
                if (key == mod_key) {
                    is_modifier = true;
                    break;
                }
            }
            if (is_modifier) {
                continue;
            }
            const ws::app::Resolution hit = resolver_.resolve({key, mods}, rung);
            if (hit.consumed && !hit.command.empty()) {
                const ws::core::Status done = commands_.execute(hit.command);
                if (!done.has_value()) {
                    // The editor's toast pair again, not an app-owned
                    // string: two different command errors inside one
                    // toast's life would re-point a shared buffer and
                    // dangle the earlier message's bytes.
                    editor_.toast(done.error().message,
                                  gui::ToastSeverity::error, 5.0f);
                }
            }
        }
    }

    // --- the members (order matters: the shell borrows them all) -------------------
    //
    // Destruction runs in REVERSE declaration order, so shell_ is
    // declared LAST: it is destroyed FIRST, while every object it
    // borrows is still alive. The shell's own fallback (~AppShell
    // calls shutdown() when the host never did) touches the borrowed
    // jobs (config.jobs), dialogs, settings, commands, resolver and fs
    // through raw pointers - with the old order (shell_ declared above
    // jobs_/dialogs_/editor_) those died first and the fallback rode
    // dangling pointers. The explicit ~CircsimApp shutdown above still
    // runs first (the ordered exit), but the member order is what
    // makes even the skipped-shutdown path safe. The same rule stacks
    // the rest: the fonts cover editor_ (whose font/font_mono point at
    // them), editor_ covers the shell's panel bodies (they draw through
    // it), and run_job_/run_progress_ sit after shell_ only because
    // their records are shared_ptr-owned and never talk back to the
    // system at destruction - jobs_ itself stays here, under shell_.

    ws::settings::StdFileSystem fs_;

    // The filesystem everything file-shaped rides: the SAF bridge's
    // write-through wrapper on android (a document picked through the
    // Storage Access Framework becomes a real sandbox file whose saves
    // push back to the picked place), this class's own std seam on
    // desktop - and on a failed bridge init too, the honest local-only
    // degrade (state files still write; the pickers refuse).
    [[nodiscard]] ws::settings::FileSystem& doc_fs() {
#ifdef __ANDROID__
        if (ws::settings::FileSystem* const saf = ws::platform::saf::fs()) {
            return *saf;
        }
#endif
        return fs_;
    }

    ws::settings::Schema schema_;
    std::unique_ptr<ws::settings::SettingsStore> settings_;
    ws::app::CommandRegistry commands_;
    ws::app::ShortcutResolver resolver_;

    GuiContext gui_;

    // The pool is declared after the dialog owner so it is destroyed first:
    // its destructor joins every worker before an in-flight picker's service
    // can be released. Marshal completions are dropped after that join.
    std::unique_ptr<ws::platform::FileDialogs> dialogs_;
    ws::platform::FileDialogs* dialogs_service_ = nullptr;  // includes Android SAF
    ws::jobs::JobSystem jobs_{2};

    float scale_ = 1.0f;
    ws::ui::r2d::Font font_;
    ws::ui::r2d::Font font_strong_;  // the semibold sibling (headings)
    ws::ui::r2d::Font font_mono_;
    ws::ui::r2d::Font font_canvas_;  // the labels' SDF face (canvas text)
    int title_bar_dark_ = -1;  // -1 = not pushed to the OS yet
    int title_bar_frames_ = 0;
    bool font_dark_ = true;  // the brightness the fonts are baked for
                             // (the stock default; a persisted light
                             // shell theme flips it on the first frame)

    editor::Editor editor_;

    std::unique_ptr<shell::AppShell> shell_;

    gui::JobProgress run_progress_;
    ws::jobs::JobHandle<ws::circsim::RunOutcome> run_job_{};
    std::uint64_t run_doc_serial_ = 0;  // the document run_job_ was submitted for

    std::string last_title_;
    int watched_index_ = -1;
    std::size_t watched_count_ = 0;
    ws::app::UndoStack::ListenerId undo_listener_ = 0;

    // The autorun probe (debug): fires circuit.run every N seconds.
    bool autorun_checked_ = false;
    int autorun_fires_ = 0;
    float autorun_secs_ = -1.0f;
    std::chrono::steady_clock::time_point autorun_start_{};

    // The live edit loop's clock origin: set once in on_setup(), read
    // every frame to feed live.now_s. steady_clock (monotonic) so a
    // system clock step or NTP jump can never look like time running
    // backwards (a deadline the clock stepped past would fire early -
    // benign - but one stepped back would stall the loop for the whole
    // step's duration).
    std::chrono::steady_clock::time_point clock_start_{};

    // The sound effects' device half (the editor's Sound struct holds
    // the policy; this owns the one process-global engine and the
    // loaded cues). Set up once in on_setup() whatever the enabled
    // setting says - the device probe is once, and a machine without
    // audio runs silent without a word beyond one warn.
    SoundHost sound_;
};

}  // namespace

#ifdef _WIN32
// The debug crash probe (temporary): on any unhandled exception, print
// the faulting address and the symbolized call tree to stderr - the
// VS-debugger call stack, headless. dbghelp loads at runtime, so the
// link line stays ws::-only. Removed once the simulate crash is fixed.
#include <windows.h>
#include <crtdbg.h>
#include <csignal>
#include <dbghelp.h>

namespace {

using RtlFn = WORD(__stdcall*)(ULONG, ULONG, void**, ULONG*);
using SymInitFn = BOOL(__stdcall*)(HANDLE, PCWSTR, BOOL);
using SymSetOptsFn = DWORD(__stdcall*)(DWORD);
using SymFromAddrFn =
    BOOL(__stdcall*)(HANDLE, DWORD64, PDWORD64, PSYMBOL_INFO);
using SymLineFn =
    BOOL(__stdcall*)(HANDLE, DWORD64, PDWORD, PIMAGEHLP_LINEW64);
using SymBaseFn = DWORD64(__stdcall*)(HANDLE, DWORD64);

// The debug CRT's assertion funnel: _STL_VERIFY (iterator debugging)
// and every invalid-parameter call land here before the CRT fast-fails
// (which would bypass the filter below). Print the assert, then raise
// so crash_filter prints the call tree at the assert site.
void invalid_param_handler(const wchar_t* expr, const wchar_t* func,
                           const wchar_t* file, unsigned line, uintptr_t) {
    std::fprintf(stderr,
                 "=== INVALID PARAM: expr=%ls func=%ls file=%ls line=%u "
                 "===\n",
                 expr != nullptr ? expr : L"?",
                 func != nullptr ? func : L"?",
                 file != nullptr ? file : L"?", line);
    std::fflush(stderr);
    RaiseException(0xE0000001, EXCEPTION_NONCONTINUABLE, 0, nullptr);
}

void abort_handler(int) {
    std::fprintf(stderr, "=== ABORT ===\n");
    std::fflush(stderr);
    RaiseException(0xE0000002, EXCEPTION_NONCONTINUABLE, 0, nullptr);
}

LONG WINAPI crash_filter(EXCEPTION_POINTERS* info) {
    static bool in_filter = false;
    if (in_filter) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    in_filter = true;
    std::fprintf(stderr,
                 "=== CRASH: code=0x%08lX addr=%p ===\n",
                 static_cast<unsigned long>(
                     info->ExceptionRecord->ExceptionCode),
                 info->ExceptionRecord->ExceptionAddress);
    if (info->ContextRecord != nullptr) {
        std::fprintf(stderr, "rip=%p rsp=%p rbp=%p\n",
                     reinterpret_cast<void*>(info->ContextRecord->Rip),
                     reinterpret_cast<void*>(info->ContextRecord->Rsp),
                     reinterpret_cast<void*>(info->ContextRecord->Rbp));
    }

    void* frames[40] = {};
    ULONG count = 0;
    const HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    const RtlFn walk = k32 == nullptr
                           ? nullptr
                           : reinterpret_cast<RtlFn>(GetProcAddress(
                                 k32, "RtlCaptureStackBackTrace"));
    if (walk != nullptr) {
        walk(0, 40, frames, &count);  // skip 0: frame 0 is this filter
    }

    const HMODULE dbg = LoadLibraryA("dbghelp.dll");
    if (dbg == nullptr) {
        std::fprintf(stderr, "crash probe: no dbghelp\n");
        return EXCEPTION_CONTINUE_SEARCH;
    }
    const SymFromAddrFn from_addr = reinterpret_cast<SymFromAddrFn>(
        GetProcAddress(dbg, "SymFromAddrW"));
    const SymLineFn line_addr = reinterpret_cast<SymLineFn>(
        GetProcAddress(dbg, "SymGetLineFromAddrW64"));
    const SymBaseFn mod_base = reinterpret_cast<SymBaseFn>(
        GetProcAddress(dbg, "SymGetModuleBase64"));
    const DWORD64 fault =
        reinterpret_cast<DWORD64>(info->ExceptionRecord->ExceptionAddress);
    const HANDLE proc = GetCurrentProcess();
    if (mod_base != nullptr) {
        const DWORD64 fbase = mod_base(proc, fault);
        std::fprintf(stderr, "fault module base=%llX rva=%llX\n", fbase,
                     fbase != 0 ? fault - fbase : 0);
    }
    for (ULONG i = 0; i < count; ++i) {
        const DWORD64 pc = reinterpret_cast<DWORD64>(frames[i]);
        const DWORD64 base = mod_base != nullptr ? mod_base(proc, pc) : 0;
        std::fprintf(stderr, "frame %2lu: %p (module+%llX)",
                     static_cast<unsigned long>(i), frames[i],
                     base != 0 ? pc - base : pc);
        if (from_addr != nullptr) {
            char buf[sizeof(SYMBOL_INFO) + 256] = {};
            SYMBOL_INFO* sym = reinterpret_cast<SYMBOL_INFO*>(buf);
            sym->SizeOfStruct = sizeof(SYMBOL_INFO);
            sym->MaxNameLen = 255;
            DWORD64 disp = 0;
            if (from_addr(proc, pc, &disp, sym) != 0) {
                std::fprintf(stderr, "  %s+0x%llX", sym->Name,
                             static_cast<unsigned long long>(disp));
            }
        }
        if (line_addr != nullptr) {
            IMAGEHLP_LINEW64 line = {};
            line.SizeOfStruct = sizeof(IMAGEHLP_LINEW64);
            DWORD line_disp = 0;
            if (line_addr(proc, pc, &line_disp, &line) != 0 &&
                line.FileName != nullptr) {
                std::fprintf(stderr, "  [%ls:%lu]",
                             line.FileName,
                             static_cast<unsigned long>(line.LineNumber));
            }
        }
        std::fprintf(stderr, "\n");
    }
    std::fprintf(stderr, "=== CRASH END ===\n");
    std::fflush(stderr);
    return EXCEPTION_CONTINUE_SEARCH;
}

void crash_probe_install() {
    const HMODULE dbg = LoadLibraryA("dbghelp.dll");
    if (dbg != nullptr) {
        const SymSetOptsFn set_opts = reinterpret_cast<SymSetOptsFn>(
            GetProcAddress(dbg, "SymSetOptions"));
        const SymInitFn init =
            reinterpret_cast<SymInitFn>(GetProcAddress(dbg,
                                                       "SymInitializeW"));
        if (set_opts != nullptr) {
            set_opts(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS |
                     SYMOPT_LOAD_LINES);
        }
        if (init != nullptr) {
            init(GetCurrentProcess(), nullptr, TRUE);
        }
    }
    SetUnhandledExceptionFilter(&crash_filter);
    _set_invalid_parameter_handler(&invalid_param_handler);
    std::signal(SIGABRT, &abort_handler);
    ws::core::warn("circsim: crash probe installed");
}

}  // namespace
#endif  // _WIN32

#ifdef __ANDROID__

// Android entry (the playground/chatter shape): native_app_glue calls
// android_main() on the app's own thread and hands over the handle the
// shell needs (AppConfig::app_handle) and the locations build reads
// (the TU-static above). chdir to the activity's files dir so every
// CWD-relative stray - an untitled document's export writes
// "circsim-results.csv" beside the working directory - lands in a
// writable place; the shell's own state goes through LocationRoots,
// never the CWD.
extern "C" void android_main(android_app* app) {
    g_android_app = app;
    chdir(app->activity->internalDataPath);
    // The SAF bridge first: its filesystem and pickers must exist when
    // on_setup() wires the shell's config (a failed init degrades to
    // the refusing pickers and the local-only seam - the bridge logs
    // why, the app still runs).
    (void)ws::platform::saf::init(app);
    ws::ui::AppConfig config;
    config.title = "circsim editor";
    config.app_handle = app;
    CircsimApp editor_app(std::move(config));
    (void)editor_app.run();
}

#else

int main() {
#ifdef _WIN32
    crash_probe_install();
    // The single-instance grab (the shell_example's rule; a posix dev
    // box has no grab TU and skips the nicety).
    const ws::platform::SingleInstance guard{"ws circsim editor"};
    if (!guard.is_primary()) {
        const std::unique_ptr<ws::platform::MessageBoxes> boxes =
            ws::platform::make_message_boxes();
        ws::platform::MessageBoxRequest request;
        request.kind = ws::platform::MessageBoxKind::warning;
        request.buttons = ws::platform::MessageBoxButtons::ok;
        request.title = "circsim editor";
        request.message =
            "another circsim editor is already running - this copy exits";
        (void)boxes->ask(request);
        return 1;
    }
#endif
    ws::ui::AppConfig config;
    config.title = "circsim editor";
    config.width = 1360;
    config.height = 820;
    // EXPERIMENTAL opt-in: CIRCSIM_IDLE_FRAMES=1 skips frames when
    // nothing changed (no input, no job delivery, nothing animating) and
    // draws a heartbeat frame every 100 ms. Off by default - the loop
    // renders every frame as it always has. Time-driven UI the editor
    // does not announce (toast timeouts, autosave, tooltip delays) ticks
    // at the heartbeat rate instead of the frame rate.
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996)  // the opt-in reads an env var
#endif
    if (const char* idle = std::getenv("CIRCSIM_IDLE_FRAMES")) {
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
        config.idle_frame_pacing = idle[0] != '\0' && idle[0] != '0';
    }
    CircsimApp app(std::move(config));
    return app.run();
}

#endif

