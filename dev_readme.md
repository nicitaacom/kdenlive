# Local development map

This checkout uses Qt 6, KDE Frameworks 6, MLT, and KDDockWidgets. It has a
custom compact workspace where the Clip Monitor can also preview the timeline.
Do not assume that the visible Clip Monitor always displays a bin clip.

## Build and run on this machine

The configured Ninja build is `/home/kali/.cache/kdenlive-compact-build`.
Its install prefix is `/home/kali/.local/kdenlive-compact`.
`/home/kali/.local/bin/kdenlive` launches that installed copy with its data path.
Changes to the build executable do not update the installed copy automatically.

```sh
cmake --build /home/kali/.cache/kdenlive-compact-build --target kdenlive modeltest effectstest subtitlestest test_cliptools cachetest trimmingtest statusbartest test_native_motioncurve --parallel 2
```

QML linting runs as part of the `kdenlive` target. Effects and other assets need
the installed data path; source the build's `prefix.sh` when running build binaries.

```sh
run_isolated_kdenlive_test() (
    build=/home/kali/.cache/kdenlive-compact-build
    testdir=$(mktemp -d /tmp/kd-test.XXXXXXXX) || exit 1
    export HOME="$testdir/home" TMPDIR="$testdir/tmp"
    export XDG_CONFIG_HOME="$testdir/config" XDG_DATA_HOME="$testdir/data"
    export XDG_CACHE_HOME="$testdir/cache" XDG_STATE_HOME="$testdir/state"
    export XDG_RUNTIME_DIR="$testdir/runtime"
    mkdir -m 700 "$HOME" "$TMPDIR" "$XDG_CONFIG_HOME" "$XDG_DATA_HOME" "$XDG_CACHE_HOME" "$XDG_STATE_HOME" "$XDG_RUNTIME_DIR" || exit 1
    . "$build/prefix.sh"
    export MLT_REPOSITORY=/home/kali/.local/kdenlive-compact/lib/mlt-7
    export QML_IMPORT_PATH="$build/bin" QT_QPA_PLATFORM=offscreen SDL_AUDIODRIVER=dummy
    program=$1
    shift
    cd "$build/tests" || exit 1
    xvfb-run -a "$build/bin/$program" "$@"
)
run_isolated_kdenlive_test modeltest '[TrackModel][Audio]'
run_isolated_kdenlive_test effectstest '[Effects]'
run_isolated_kdenlive_test subtitlestest
run_isolated_kdenlive_test test_cliptools
run_isolated_kdenlive_test cachetest
run_isolated_kdenlive_test trimmingtest '[CP]'
run_isolated_kdenlive_test statusbartest
run_isolated_kdenlive_test test_native_motioncurve
```

After validation, update the local installation with:

```sh
cmake --install /home/kali/.cache/kdenlive-compact-build
```

A running application keeps its loaded code; restart it to use an updated build.
When launching a build binary, set `QML_IMPORT_PATH` to the build's `bin` directory
and use an isolated `XDG_CACHE_HOME` to avoid mixing cached QML from older builds.
Use a separate configuration and Xvfb for GUI checks without altering the user's
open project or dock layout. Also set `TMPDIR` to a dedicated test directory:
Kdenlive puts its startup crash marker there, so sharing `/tmp` with the user's
editor can cause a misleading recovery prompt. See `dev-docs/build.md` for a portable setup.
Xvfb isolates the display, **not audio**. Create a dedicated PulseAudio null sink
with `pactl load-module module-null-sink sink_name=kdenlive_codex_test`, then launch
test applications with `PULSE_SINK=kdenlive_codex_test SDL_AUDIODRIVER=dummy`.
Never change the user's default sink, master volume, or running application's
streams. Rendering to files and decoding PCM do not require speaker playback.

## Output files named by the user

Rendering, saved render scripts, transcoding, frame export and generated clips
all call `ProjectItemModel::overwriteBlockedMessage(path)` before they create the
file. A path holding the source or proxy file of a Project Bin clip shows an
error with no overwrite choice. This includes symlinks, image sequences and the
extra names made by guide or audio track export. A new feature that saves a media
file makes the same call. Coverage is `[RenderOverwrite]` in
`tests/rendermodeltest.cpp`.

## Timeline, captions and clip tools

The docked **Timeline** tab sits to the left of **Sequence** when the timeline
has its own panel. Drag or double-click the tab to undock it. Floating panels
and groups with other tabs keep the standard dock controls. This behavior lives
in `src/kddocksetup.cpp`, `TimelineTabs` and `Timeline.qml`.

Double-click a video or image clip for **Quick Effects**, or select it on
the timeline and press **Enter** or **Shift+E**. Press the number shown on
a tile to open it. Audio clips offer fades and gain. To edit a title, select
it in the bin or on the timeline and press **Enter**, or double-click it.
Press **Alt+D** on the timeline to edit a clip's position and duration.
**Esc** or a click outside closes Quick Effects and the duration popup.

Use **Ctrl+Enter** to apply edits in dialogs with a single primary action.
**Esc** cancels. **Ctrl+S** shows a checkmark and **Saved** after writing
the project. Pressing it again shows **Already saved** without pausing playback.
Save and paste confirmations replace each other immediately. Background progress
and errors stay visible alongside the latest confirmation.

- Use **Copy image** in a browser, then **Ctrl+V** on the timeline. The
  still starts at the playhead and uses the default image duration. Opaque
  pixels cover the video. Transparent areas and margins outside the image
  show the lower tracks. Kdenlive picks a free visible track at or above the
  active one, above any footage overlapping the paste, and adds a video track
  if needed. The timeline reveals the pasted clip and the status bar names
  the track. **Ctrl+Z** undoes the paste in one step.
  The PNG stays in `pasted-images` under the project data folder for redo
  and saved projects. Repeated pastes of the same PNG reuse the bin clip.
  Copying a link alone does not download the image.
- **Ctrl+T** opens a new title. Type to create a centered text item or
  select an item and press **Ctrl+L** to edit it. Use **Ctrl+B**, **Ctrl+I**
  and **Ctrl+U** for bold, italic and underline. **Reveal** animates letters,
  words or lines. The time sets the interval between them. **Advanced**
  contains positioning, rotation, gradients, shadows and detailed timing.
  Copying and pasting a title gives the pasted title its own bin item.
  You can copy from the bin to the timeline, within the timeline or within
  the bin. Bin copies get a number to distinguish them from the original.
  The timeline shows the topmost non-empty text item, including in older
  projects with stale bin names. Graphics-only titles use the bin name.
  Both **Create Title** and **Update Title** show **Ctrl+Enter**.
- Hover on either side of a video cut for 750 ms to show **+**. The clip
  and trim handles remain draggable. The effect stack also has **+ Effect**
  and **+ Transition**. Select either adjacent clip. When both ends have
  a cut, choose **At start** or **At end**. The **Rotate** tab puts the
  two camera rotations first. Use **Esc** to return, **Ctrl+F** to search and
  **Alt+D** to set the total time across both shots from 1 to 5 seconds.
  Double-click a preset to confirm its duration, or use **Add Transition**
  to apply the displayed time directly. After adding a camera move, change
  **Duration** in **Camera Motion** on either side of the cut and press
  **Apply** or **Enter**. Undo restores both sides together.
  **Add Slide.mp3** places a sound from the [Slide folder](https://drive.google.com/drive/folders/1tkddHvG06FXINJ_sl3RdXlAG0W1QlhIL)
  on a free audio track with its peak at the cut. The arrow offers five
  variations. Each file downloads on first use and is reused across projects.
  Camera previews use that duration. The moves pair a short departure with a
  longer arrival, with mirrored edges, motion blur and color separation.
  The pairs are in `data/effects/templates/camera_transitions.xml` alongside
  the numbered presets described in `plans/native-transition-catalog.md`.

Title thumbnails from the bin, timeline and cache share
`KThumb::renderThumbnail`. MLT's Qt title renderer can race inside
`QGraphicsItem::setData` when two scenes are drawn at once. The helper
keeps drawing and releasing those scenes together. A thumbnail job carries
the source hash so a late result cannot overwrite a more recent edit.
`cachetest` covers concurrent rendering and late results. For an interactive
check, open a project with several titles in a fresh test profile, copy a
title, edit the copy, undo, redo, save and reopen the project.

The clip tools are also available from the clip's context menu and **Tool**.
Use **Edit** in the effect stack to revisit a tool. Applying an edit creates
one undo step.

- **Clip Animation** has independent **In** and **Out** presets for effects
  at opposite ends of a clip. **Combo** enters and immediately returns to
  the same side. **Fit clip** places the turn halfway through the clip and
  adjusts when you trim it. Enter seconds per direction for a shorter move.
  The object stays hidden after the exit. Set the duration to zero to restore
  **Fit clip**. Older projects use **Fit clip** when both presets and durations
  match. Select **Separate In and Out** under **Timing** in the effect stack
  to keep a pause between matching presets.
  **Left & back** slows down as it enters and levels out from a small
  clockwise tilt. The exit leans the other way and accelerates later.
  The other directions mirror these curves. Horizontal slides and
  whooshes keep the original size. The zoom presets with **Natural**
  easing pass the resting size and settle back.
  **Linear** keeps slides and zooms at constant speed. Transparent objects
  rotate and scale around their visible bounds. Short clips compress the
  entrances and exits to fit.
  **R** replays the motion. **½×** slows only the preview.
  **Alt+1**, **Alt+2** and **Alt+3** switch tabs. **Alt+D** edits the duration.
  Scroll past the first set of thumbnails for the six camera moves.
- **Zoom and Follow** opens in **Set focus**. Click the subject at different
  times for an interpolated camera path, or draw a box and use **Track forward**.
  Use the marks under the slider to revisit points. Tracking follows position
  from visible image detail. If the subject disappears or changes substantially,
  draw a new box or add points manually. **Start here** and **End here** limit
  the zoom to a section of the clip.
- **Green Screen** supports a sampled color, automatic edge sampling, green
  and blue presets. Inspect **Matte** to see what remains. White stays opaque.
  The checkerboard, black and white backdrops only affect the dialog preview.
- **Transform** (**Ctrl+Shift+T**) inserts the same effect as the clip menu.
  **Enter** or **Ctrl+Enter** keeps the edit and closes the handles. **Esc**
  cancels a new Transform or restores an existing one. When paused, a single
  keyframe applies to the whole clip. Add a second keyframe to animate the
  change. **Ctrl+S** saves the project to disk.
- **Add Captions** (**Ctrl+Shift+C**) accepts one line per caption, short phrases or a multiline
  caption. Fit the text to a clip or zone, or start at the playhead with a
  fixed time per caption. Press **Ctrl+Enter** in the text box to apply.
  Existing subtitles can use **Animate** in the subtitle panel or **Edit and
  Animate Captions** on the timeline. Appearance can be applied to a selection
  or a whole layer. The subtitle track retains editable text and timing.

`src/cliptools/` contains the editors and the shared image operations. The
effect definitions in `data/effects/` and the MLT module containing
`src/nativeeffects/filter_cliptools.cpp` are installed together. New screen
keys precede zoom, and zoom precedes clip animation. Editing an existing
effect respects its stack position. Focus points use source frames so trimming
the clip preserves the target path. `test_cliptools` exercises the native
filter callbacks with transparent images, trimmed ranges and moving subjects.

Caption appearance is stored in `SubtitleEvent`. The ASS file includes
standard override tags for rendering and a versioned comment for editing.
Keep the project's subtitle file with the project. SRT carries plain text
and timing. Render visible subtitles into the video to retain animation.
`subtitlestest` covers text splitting, frame allocation, undo, ASS round trips
and SRT exports.

## Timeline track headers and audio gain

- `src/timeline2/view/qml/TrackHead.qml`: header buttons, mute, and volume dial.
- `src/timeline2/view/qml/Timeline.qml`: header delegates and minimum width.
- `src/timeline2/model/timelineitemmodel.*`: QML roles and undoable gain gestures.
- `src/timeline2/model/trackmodel.*`: track tractor and built-in volume filter.
- `src/audiomixer/mixerwidget.*`: mixer sliders and recording controls.
- `src/audiomixer/mixermanager.cpp`: mixer registration and model synchronization.

The mixer volume filter uses `mlt_service=volume` and `internal_added=237`.
It is separate from user-added Volume effects. The dial and mixer must share this
filter, preserve unity gain at 0 dB, and save it with the track's MLT service.
Recording input gain is a separate control. Regression coverage is in
`tests/modeltest.cpp` under `[TrackModel][Audio]`.

## Monitor previews

- `src/monitor/monitormanager.cpp`: compact timeline binding and refresh after effects.
- `src/monitor/monitor.cpp`: source clip selection, producer binding, empty-preview state.
- `src/monitor/videowidget.cpp`: MLT consumer and Quick widget clear color.
- `src/monitor/view/ClipMonitor.qml`: monitor overlays and compact presentation.
- `src/monitor/view/AudioView.qml`, `AudioZoomBar.qml`: waveform backgrounds.
- `src/monitor/view/EmptyPreview.qml`: empty-preview message.

Changing the widget clear color alone does not override an opaque QML waveform
background or its full-clip selection tint. Check both source audio clips and
audio-only timeline previews, then switch back to video to ensure the black
fallback does not obscure real frames.

## Inserting and displaying effects

- `src/timeline2/view/timelinewidget.cpp`: right-click favorites menu and target clip.
- `src/timeline2/view/timelinecontroller.cpp`: `addEffectToClip()` and `showAsset()`.
- `src/timeline2/model/timelinemodel.cpp`: `addClipEffect()` and undo/redo.
- `src/effects/effectstack/model/effectstackmodel.cpp`: effect creation and active row.
- `src/assets/assetpanel.cpp`: parameter UI for the selected effect stack.
- `src/mainwindow.cpp`: dock visibility and `raiseEffectStack()`.
- `data/effects/volume.xml`: Volume's animated `level` parameter in dB.

Selecting a clip follows the automatic-raise preferences. Explicitly inserting an
effect opens its controls even when the Effect/Composition Stack dock was closed.
KDDockWidgets needs `open()` as well as `setAsCurrentTab()` to reveal a closed dock.

## Audio Visualizer

Select an audio clip on the timeline and use **Tool → Audio Visualizer…**. The
dialog analyzes that selected cut and creates an exportable color producer on a
new video track. Select its timeline layer and use the same tool to edit it.
The Project Bin search also shows an **Audio Visualizer** tool result for
`visu`, `visualizer`, `visualiser`, `spectrum`, and matching multiword queries.
Click that result or press Enter to open the same editor. Clearing the search
hides the tool result and restores the normal media list. This discovery row is
in `src/bin/bin.cpp`, between the tags panel and the clip view; keep that layout
order when rebuilding tree/icon views.
Creating the bin asset, track and clip is one undo command; editing settings is
another. A generated asset stores the native effect in its bin effect stack, so
editing it also updates other timeline instances of that same asset. The dialog
also recognizes a visualizer effect attached to an individual timeline clip.

- `src/audiovisualizer/visualizerdialog.*`: editor, analysis worker, MLT preview,
  timeline insertion, media controls, speech recognition and subtitle import.
- `src/audiovisualizer/spectrum.*`: shared FFT analysis and QPainter drawing.
- `src/audiovisualizer/captionclient.*`: provider protocols, timestamp parsing,
  model discovery and text refinement, with keys held only in memory.
- `src/nativeeffects/filter_audiovisualizer.cpp`: native MLT renderer used both
  by the dialog preview and by monitor/export consumers.
- `data/effects/audio_visualizer.xml`: URL parameters for spectrum, background,
  portrait and extracted audio; a fixed JSON parameter stores style settings.
- `src/mainwindow.cpp` / `src/kdenliveui.rc`: the tool action and menu entry.

Analysis decodes the selected source range to 32 kHz mono PCM and extracts 64
logarithmic frequency bands using a 4096-sample Hann window. The `.kdviz` data and
extracted `.wav` live under the project's media output folder in
`audio-visualizers/`; keep them with the project. Spectra are a snapshot of the
analyzed cut, including its clip effects. Later edits to the source audio require
creating a new visualization. Rendering uses deterministic smoothing over past
frames, so backward seeks and trims retain their original source timing. MLT's
filter position excludes its in-point: add `mlt_filter_get_in()` when reading it.

Background images fill the frame. Shorter video backgrounds loop silently;
`audio_index=-1` and `set.test_audio=1` prevent background audio from being mixed.
The optional center image is cropped to a circle. Black is the default.

**MLT ownership:** `Mlt::Profile(mlt_profile)` owns its argument. Clone a borrowed
profile with `mlt_profile_clone()` and keep it alive longer than its producer.
`Mlt::Service::profile()` allocates a clone; wrap it in `unique_ptr`. XML cloning
a cut restores the full parent: restore the timeline cut's explicit in/out
before analysis. The effect import property is `kdenlive_id`, with an underscore.
MLT only resolves relative filenames on recognized properties. Keep spectrum data
in `filename`, background in `resource`, portrait in `filter.resource`, and
extracted audio in `av.file`; custom path property names break saved exports.

OpenAI and Grok speech APIs produce the initial timed captions. Claude, DeepSeek
and Nous default to existing local Whisper, then refine text through the selected
provider and model. A separate speech provider/key can also be chosen. Reasoning
effort depends on model support; provider default omits that option. Models are
loaded from each provider, and model fields remain editable. API keys are never
serialized to projects or application settings. Caption refinement preserves all
original cue times and refuses malformed responses. Import creates normal
editable Kdenlive subtitles at the audio clip's timeline position.

Configure/install Whisper through Kdenlive's speech settings before using the
local engine. `data/scripts/whisper/whispertosrt.py` takes source, model and
`key=value` options, and writes SRT beside the extracted WAV.

```sh
cmake --build /home/kali/.cache/kdenlive-compact-build --target kdenlive test_audio_visualizer --parallel 2
QT_QPA_PLATFORM=offscreen MLT_REPOSITORY=/home/kali/.local/kdenlive-compact/lib/mlt-7 /home/kali/.cache/kdenlive-compact-build/bin/test_audio_visualizer
```

`test_audio_visualizer` verifies actual FFT frequencies/silence, binary data
validation, native rendering, reverse seeks, trims, background changes, subtitle
times and asynchronous HTTP requests against local mock servers for all five
providers. It also checks OpenAI/Grok multipart transcription and diarization.
No credentials, provider calls or audio playback are needed for these tests.
Live-provider behavior still requires the user's key and a supported model.
