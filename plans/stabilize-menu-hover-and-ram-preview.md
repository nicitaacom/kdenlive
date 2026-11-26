# Stabilize menu hover and make Ctrl+B preview progress visible

## File and Edit hover

- Keep the active menu bar and its item geometry stable while the pointer moves inside **File**, **Edit**, or another top-level item. Recompute the dock host, menu layout, and overflow only when the workspace, actions, available width, or theme changes.
- Use a steady hover highlight on the top-level items. Repaint the affected items when the hovered action changes. Preserve click, keyboard navigation, open-menu switching, and the floating-panel recovery controls. [Qt menu bar behavior](https://doc.qt.io/qt-6/qmenubar.html)

## Ctrl+B progress, RAM, and contrast

- Animate the **yellow segment under the timeline timestamps** from left to right as the current chunk renders. Keep queued chunks red and turn completed chunks green once they’re usable. Use each chunk’s actual frame range so short final chunks and different chunk-size settings align with the ruler.
- Show **Rendering RAM preview · 42%** in the visible status bar alongside available RAM and the configured limit. Calculate progress from frames processed across the current job, with updates capped at 10 per second. Keep animation confined to the active ruler segment, and stop it on completion, cancellation, or failure. [MLT frame progress source](https://github.com/mltframework/mlt/blob/master/src/modules/avformat/consumer_avformat.c)
- **Cache what fits.** Use the same RAM and shared-memory calculation for the status display and the render decision. If only part of the range fits, start from the In point, keep the usable frames, and show how much of the selection was cached. If zero frames fit, explain whether available RAM, shared memory, or the configured limit blocked the job. If memory runs low during rendering, stop further caching and retain completed chunks.
- Show **RAM preview cleared** when an edit or **Clear RAM Preview** releases the cache. Keep the In/Out selection and show the amount released when known. Replace the bright status-strip flash with readable themed text and a warning icon. Keep progress and memory figures visible when long clip names compete for space.

## Preview reliability and performance

- Keep the visible monitor on the live timeline while Ctrl+B prepares, renders, or clears the cache. In compact layouts, bind the visible Clip Monitor when the first video arrives or the sequence changes. Show **No video** only when the monitor’s current source lacks video.
- Route completed and removed chunks to the visible monitor. Refresh a paused frame once when its displayed chunk changes. Avoid restarting playback or rebinding an unchanged producer. Update ruler spans incrementally and keep frame progress from rebuilding the ruler or scanning timeline clips.
- Remove blocking renderer waits from interactive RAM-preview start, stop, and replacement. Serialize replacement jobs through process completion and ignore late events from the old job. Preserve ordinary disk preview behavior and keep RAM caches session-only.

## Verification and rollout

- On Xfce/X11, sweep the pointer inside **File**, **Edit**, and the overflow control in light and dark themes, both idle and during Ctrl+B rendering. Check for steady highlighting and no menu rehosting, layout rebuilds, or monitor refreshes caused by those pointer moves.
- Test full, partial, and zero-fit renders, memory dropping during a render, cancellation, repeated Ctrl+B, clear after an edit, and sequence switching. Verify accurate progress, readable status text, correct ruler boundaries, and live video before, during, and after caching. Cover both compact and standard monitor layouts.
- Run the timeline preview regression tests, then build and validate **Kdenlive and its renderer together** in an isolated session. Install both through the existing local build workflow and verify the normal launcher uses the tested installation. Preserve the open project through Kdenlive’s normal save prompt. [Local build instructions](/home/kali/Documents/GitHub/kdenlive/dev_readme.md:7)
