# 15 Plugin hosting

Status: **draft**. Stack-dependent. Requirements come from doc 09; this doc says how they are met
with JUCE and Tracktion Engine. Items are *proposed* unless marked decided.

## Formats

| Format | First release | Basis |
|---|---|---|
| VST3 | yes | Hosted by JUCE in-tree. One VST3 was loaded, played and had its editor opened on a Wayland session in the first spike. |
| LV2 | yes (decided 2026-12-24) | Hosted by JUCE in-tree. The eight assertions of the first spike were investigated in WP8: one is a debug-only check that a URI is not a file path, which LINA avoids by making plugins from the URI alone, and seven are JUCE's debug-only parameter-ID checks meant for AAX, switched off with `JUCE_DISABLE_CAUTIOUS_PARAMETER_ID_CHECKING=1` (a JUCE setting, approved 2026-12-24). The plugin then loaded, played and round-tripped its state. |
| CLAP | later | Neither JUCE nor Tracktion hosts it. It would be our own host code. |
| LADSPA, VST2 | no | |

## Scanning

1. Scanning runs in child processes with LINA's own scanner, built on JUCE's plugin formats
   (WP8, 2026-12-24). Tracktion's scanner mechanism was not used: it has no time limit, scans LV2
   inside the calling process, records no reason for a failure and reuses one child for many
   plugins. The LINA executable recognises `--lina-plugin-scan` before anything else starts and
   acts as the child.
2. One child examines one VST3 bundle or one LV2 plugin URI; one more child lists the LV2 plugins
   in the LV2 folders. The child makes each plugin, prepares it, processes one block of silence,
   asks for its state and releases it, so a plugin that crashes or hangs when made or run is
   caught, not only one that fails to load. For a VST3 module the child also reads each class ID
   from the module's factory; a file without a factory fails as "not a VST3 module".
3. A child gets 30 s per plugin and 60 s for the LV2 listing. On timeout or stop it is killed,
   and waited for at most 2 s more; one that cannot be reaped is recorded as "could not be
   stopped". A child reaped by someone else is recorded as lost, never killed by a reused process
   number. Children inherit no open descriptors from LINA. Each scan writes its reports in a
   folder of its own, and the cache is replaced atomically, so two LINA processes scanning at once
   do not mix their results.
4. A plugin that crashes, hangs or refuses while being scanned is recorded as failed, with the
   reason, and is not scanned again until its files change or a rescan asks for it.
5. Results are cached in `<storage>/plugins/cache.xml` (version 2), stamped per bundle with the
   total size of its regular files and the newest modification time of any entry, over at most
   4096 entries. Start-up reads the cache, hands it to the engine, and runs the scan on a thread
   of its own after the window is shown; it never waits for a scan (doc 11).
6. The user can see the list of found and failed plugins and trigger a rescan: the scanner
   supports both (a rescan of everything, a retry of failed plugins); the interface is WP11.
7. Plugins are identified by the format's own identifiers (doc 16): an LV2 plugin by its URI, a
   VST3 plugin by its 128-bit class ID. JUCE's own identifiers (its 32-bit hash of the class ID,
   which can collide) are used only inside the engine; two VST3 plugins with the same JUCE hash
   are told apart by class ID, then by class name. When the same plugin is installed twice, the
   first listed copy is used everywhere.

## Running plugins

1. **First release (decided 2026-11-13):** plugins run inside the LINA process. A plugin that
   crashes takes LINA down; the recovery copy limits the loss (docs 09 and 10).
2. **Later:** isolation of running plugins. Tracktion lets the application replace the function
   that creates plugin instances, which is the place to attach a bridge to a host process. The
   bridge itself is a substantial component and is not designed here.
3. Instruments and effects are told apart from the plugin's own description. A MIDI track
   accepts one instrument at the head of its chain (doc 09).
4. Hosted plugins run as a LINA subclass of Tracktion's external plugin, which hands the device's
   parameter values over again after every initialisation: JUCE's LV2 host makes the instance
   anew when playback is prepared and loses values set since the last processed block.

## Editor windows

1. A plugin's editor is a JUCE-created top-level X11 window. On a Wayland session it runs through
   Xwayland, next to the native Wayland main window. Confirmed working by the owner for one VST3
   on 2026-11-13: the window opened, responded, and the main window stayed live.
2. Not yet checked, and to be tested before the first release:
   - whether an editor stays above the main window and is grouped with it;
   - scaling on high-density and fractionally scaled displays, where Qt and JUCE take different
     paths;
   - where keyboard input goes: an editor that has focus swallows the transport keys;
   - plugins that open blocking dialogs of their own, which can starve Qt's event loop while
     open (doc 13);
   - LV2 plugin interfaces.
3. Each editor window is titled with the track and device name, given by the caller. Closing
   the main window, or destroying the engine, closes all editors. A window the user closes hides
   itself and is destroyed on the next call into the hosted plugins.
4. A plugin without an editor, or whose editor fails to open, gets a generic parameter panel
   built in QML from its parameter list.
5. Embedding an editor inside the main window is not planned; it would require running Qt on
   X11 as well.

## Parameters and automation

1. A plugin's parameters are exposed to the document by the format's own stable parameter
   identifier, not by position in its list, so that automation survives plugin updates that add
   parameters: a VST3 parameter by its numeric ParamID, an LV2 parameter by its port symbol or,
   for a patch parameter, its property URI (doc 16). The engine translates to and from JUCE's
   names (`sym:`, `des:`).
2. Parameter changes made from LINA (automation lanes, the generic panel, mapped controls) are
   commands and are undoable.
3. Changes made inside a plugin's own editor are captured as part of the plugin's state (below)
   and are undoable as one step per gesture (decided 2026-12-24, replacing the decision of
   2026-11-13 that they were not undoable).

## Plugin state

1. The document stores, per device: the plugin's format, identifier, name, vendor and version,
   and its opaque state (docs 09 and 10; encoding in doc 16).
2. State is pulled from the running plugin and written into the document by a command when the
   plugin reports that its state changed, and before the device is duplicated or copied. Saving
   and recovery copies use what the document already holds. As built (decided 2026-12-24): the
   app checks every 100 ms; a device whose plugin has reported changes and then been quiet for
   0.5 s becomes one undoable step, "Change <device name>", so a burst of reports is one step.
   While the user is in a gesture of their own the pull waits for it to end. Pending changes are
   also taken before every edit, undo and redo, which covers duplicating and copying. Values LINA
   itself hands to a plugin are not counted as the plugin's changes, and never cancel one that is
   pending. If the state cannot be stored, the document is left as it is and a notice shows.
3. Consequence: saving an unchanged project does not ask plugins for their state again, so the
   saved bytes do not change (doc 10). The fit check found that Tracktion's own saving re-fetches
   state on every save; LINA does not use that path.
4. A plugin that never reports state changes would be saved stale. To cover that, state is also
   pulled for every device when the user saves explicitly, and the document is updated only if
   the bytes differ, as one undo step "Plugin state" (kept, decided 2026-12-24). A device whose
   stored state could not be restored is skipped, so its stored state is kept and still reported
   missing (doc 09 rule 9). Save As pulls into the target folder; if it fails, nothing of it
   remains: no extra undo step, and state is still read from the old folder.
5. A stored state that could not be read is tried again when the folder state is read from
   changes. An untitled project reads no stored state.

## Missing plugins

1. A device whose plugin is not installed is shown as missing with the stored name and vendor,
   passes audio through unchanged, and keeps its stored state untouched (doc 09). The engine
   already behaves this way for the audio path.
2. Installing the plugin and rescanning restores the device without reopening the project: the
   placeholder becomes the plugin in place, with its stored state. Built in WP8.

## Delay compensation

1. Plugin-reported delay is compensated by the engine across tracks and through return tracks;
   the fit check confirmed this in source. LINA reads the total and shows it (doc 09).

## LINA's own plugins (GRAVE)

Decided 2026-12-23 (doc 17); how it is built is *proposed* until the work package that builds it.

1. Each GRAVE device's sound is one implementation in a library of LINA's own with no JUCE, Qt or
   Tracktion types, safe for the audio thread and testable by offline render.
2. Inside LINA a GRAVE device is an engine plugin of LINA's own, like the audio player, placed in
   the track's chain; it is not scanned and does not go through this doc's hosting path. Its
   controls are drawn by LINA's interface (doc 09 rule 6 does not apply).
3. The standalone LV2 and VST3 plugins are built with JUCE's plugin wrapper, already a
   dependency. CLAP needs a library beyond JUCE: the owner approved CLAP in principle on
   2026-12-23, and the exact library is approved when that work starts.
4. LINA's tests host the standalone builds through this doc's own hosting path, so they double as
   test plugins for the hosting code.

## Open questions

1. When does isolation of running plugins get scheduled: right after the first release, or only
   if crash reports show it is needed?
