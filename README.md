# macOS-for-Windows

A native x64 desktop overlay for Windows 11. The Dock and its panels follow the pointer across monitors, including while the launcher is open. Windows taskbars are hidden on all displays for the session.

## Run

Download `macOS-for-Windows.exe` from [Releases](https://github.com/getfers/macOS-for-Windows/releases) and launch it as your desktop user. The portable EXE contains the C++ runtime. A hardware D3D11 device and the Windows desktop compositor are required.

For installation in Program Files, run `macOS-for-Windows-Setup.exe`. Setup creates Start menu shortcuts and offers optional sign-in launch for the current user. Silent setup leaves this option off on a fresh install. The uninstaller requests a graceful exit before removing the executable. Close other users' sessions of the program before uninstalling a shared installation.

**Exit with Ctrl + Shift + Q.** The Dock context menu and its background-app panel also offer **Выход**. The Dock menu remains accessible while Explorer's notification area is hidden. Startup checks that the emergency hotkey is available before changing Explorer.

## Controls

| Gesture | Result |
| --- | --- |
| Hover over a Dock icon | Magnify the icon and its neighbours |
| Move the pointer to the bottom edge | Reveal the Dock when the foreground window covers it |
| Choose **Автоскрытие Dock** in its context menu | Toggle automatic hiding |
| Right-click empty Dock space and choose **Автозапуск с Windows** | Toggle the current executable in the user's Run key. The check mark reflects the registry each time the menu opens. Removing a legacy machine-wide Setup entry requires confirmation and administrator rights. |
| Click an icon | Activate its first window, or launch a pinned executable |
| Right-click an icon | Open or activate the app, pin or unpin it, end its task, or close its windows |
| Drop an EXE or an application shortcut onto a Dock | Pin its executable on the Dock |
| Press either Win key or click the Apple silhouette | Open the fullscreen launcher on the active monitor |
| Choose **Все ›** and **‹ Назад** | Switch between the app library and the Windows pins and recommendations |
| Click the search field and type | Search installed desktop and packaged apps across all categories |
| Press Enter or click a result | Launch that app |
| Click the input indicator or speaker in the Dock | Cycle the focused window's input layout or open the volume mixer |
| Click the bell or date in the Dock | Open the notification panel and launch Windows Notification Center |
| Hover over the Island | Open music controls in normal mode. Above a maximized window, follow the Island sideways and click it to open the player |
| Click a button on the Island | Open the player or the square cover. Click the square cover button again to collapse it |
| Click the caret in the Dock | Open background application icons and the Exit command |

The Dock groups windows by Windows app identity or executable path. It widens, scales the icons and wraps them into extra rows as needed. Dots identify groups with open windows. A maximized window or a foreground window crossing the lower edge of the monitor hides the Dock when auto-hide is enabled. The last four physical pixels of the active monitor reveal it. The centered Island stays 182 × 32 DIPs. Above a maximized window, it slides away from the pointer to expose the underlying tabs. The expanded player stays in place. Leaving the title area returns the collapsed Island to the center. A foreground borderless window covering the active monitor is treated as a game unless it is a recognized browser. This hides the overlay until focus leaves the game or the physical Win key opens the launcher. Hover over the Island to reveal the cover button. It toggles a square with the selected Windows media session's thumbnail, source icon and animated playback indicator. Thumbnail availability depends on the player.

The launcher fills the active monitor with a glass backdrop. The search field sits at the top center and the category cards and app grid span most of the display, with up to seven columns. Click outside a card, app or control to close the launcher. Click either mouse button outside a Dock popup to dismiss it. The launcher search glass brightens and displays a caret when clicked. A startup worker caches AppsFolder entries, Start Menu shortcuts and registered classic apps. It also reads local Steam, Epic Games, EA and GOG installation records. Apps with no icon use a glass fallback. Each client must expose a supported installation record or shortcut. The render thread creates Direct2D bitmaps in batches on its own device context. Each launch uses the registered Shell item or its shortcut independently of its icon. The mixer shows master and app levels in draggable glass capsules. Click the output row for Windows sound settings or scroll to reach more sessions. Interface labels are displayed in Russian. Windows and installed apps supply app names, audio device names and track metadata in their own languages.

### Windows integration

The home screen reads the ordered Windows 11 Start pins with [Export-StartLayout](https://learn.microsoft.com/windows/configuration/start/layout). A background worker runs Windows PowerShell without a profile or console, removes its temporary JSON export, and watches for changes to the Start layout timestamp on subsequent opens. If export is unavailable it checks the legacy StartMenu pin folder. Recommendations use local Recent links, newly added Start shortcuts and up to two apps opened in this session. Their order can differ from Microsoft's personalized recommendations.

On first use and settings reload, the Dock imports the current user's Taskband Favorites in Shell item order and checks the TaskBar shortcut folder for additional entries. The binary registry value is read-only and its format varies between Windows builds. Unrecognized formats fall back to the folder. Pin and drop actions save a local override and request the corresponding Explorer action. Where Explorer omits that action, the Dock mirrors shortcuts to the pinned folder and backs up removed shortcuts in `%APPDATA%\macOS-for-Windows\Unpinned`. Explorer may ignore folder edits, especially for Store apps. User-initiated pin changes persist after the overlay exits.

## Configuration

The first launch creates `%APPDATA%\macOS-for-Windows\config.json`. Use **Открыть папку настроек**, edit the UTF-8 file and choose **Перечитать настройки**. A malformed file leaves the current configuration active. Pin changes use a temporary file and an atomic replacement. Missing executables stay in the list so a disconnected drive can be reattached.

```json
{
  "pinned": ["C:\\Windows\\explorer.exe"],
  "followTaskbar": false,
  "dockAutoHide": true,
  "weather": null
}
```

Set `"followTaskbar": true` to resume importing Windows pins in place of manual overrides. The original single Explorer default migrates automatically. A dropped shortcut contributes its executable path. The app context menu can also pin registered AppsFolder entries. Closing an app posts a close request to its tracked windows. Ending a task terminates their owning processes when Windows permits it and skips the session shell and hosts shared by other app groups. Shortcut arguments and working directories are outside the pin format. With `"weather": null` (the default), a background WinHTTP request to ipwho.is uses your public IP to estimate a location. To bypass IP lookup, set latitude and longitude for your chosen city. For example, use {"latitude": 52.52, "longitude": 13.41} for Berlin. Open-Meteo receives coordinates rounded to two decimal places. If the network is unavailable, the Dock retains the last reading from this session and retries at the next update. It requests temperature and WMO conditions every 15 minutes while running. Data by [Open-Meteo](https://open-meteo.com/en/docs).

## Rendering and idle work

One D3D11 hardware device backs Direct2D, DirectWrite and DirectComposition across all overlays. Shell icons and thumbnails are decoded through WIC. Each visible Dock icon has a retained composition visual. Pointer movement retargets a damped spring, which DirectComposition evaluates between input events. The UI thread waits in `GetMessageW` between events. While the Island, launcher or a window transition is moving, a worker waits for DWM presentation and requests one frame at a time. A performance counter timestamps the spring response. The clock schedules its next minute boundary. Playback, battery, cursor and desktop events trigger the other updates.

The glass panels sample the active monitor through DXGI. A D3D11 shader uses a rounded signed-distance field, inward Snell refraction (IOR 1.48), a single RGB sample with zero dispersion and separable Gaussian blur. A light tint and a single specular rim preserve the background colors. The blur pass covers only the required part of the desktop, with padding for the sampling kernel. The renderer reuses Island surfaces, batches composition updates and reduces capture frequency on an idle desktop. SMTC covers retain their native resolution up to the device limit and use a centered aspect-fill crop with high-quality cubic interpolation. The backdrop is bound to the root visual, so child visuals keep their text, native icons and artwork in front of it. Desktop pixels are processed locally. The app excludes its overlays from capture and uses a translucent fill if capture is unavailable. The optical treatment follows [Glisse](https://glisse.kelvinzhang.ca/).

## Session recovery

The UI starts a second instance of the same executable in recovery mode. Only that instance changes Explorer. It saves taskbar visibility and work areas for every connected display and restores them on exit. Pointer movement only repositions the overlay. Global autohide stays in its existing state. WinEvent callbacks hide taskbars and the native Start menu when Explorer tries to show them. The callbacks run after Windows posts visibility events, so a transient Explorer frame is possible if another process opens Start directly.

A normal exit wakes the helper and waits for restoration. If Task Manager terminates the **UI process alone**, the process handle signals independently of destructors, exception handlers or the message loop. Both processes exit after restoration. There is no Windows service or scheduled task. An explicit sign-in option in Setup or the Dock and the JSON preferences are persistent by design.

Windows cannot give an application a final callback after forced termination. Ending the entire process tree, killing the recovery process, sudden power loss or a hung Explorer can prevent or delay restoration. The shell's own work-area recalculation can also race another appbar. Recovery is asynchronous. Details are documented in [Microsoft's process termination reference](https://learn.microsoft.com/en-us/windows/win32/procthread/terminating-a-process) and [SystemParametersInfoW](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-systemparametersinfow).

## Build and package

Use Visual Studio 2022 or newer with Desktop development with C++, a recent Windows 11 SDK with C++/WinRT, Git, CMake 3.20+ and NSIS 3. The first configure fetches a pinned commit of nlohmann/json 3.11.3. An offline checkout can be supplied with `-DFETCHCONTENT_SOURCE_DIR_NLOHMANN_JSON=<path>`.

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
Push-Location build
cpack -G NSIS -C Release
Pop-Location
```

Outputs are `build/Release/macOS-for-Windows.exe` and `build/macOS-for-Windows-Setup.exe`. The application uses the static MSVC runtime in Release. The installer and portable binary are unsigned.

## Verification

The native self-test checks signed monitor coordinates, work-area remapping, DPI conversion, spring endpoints, pin validation and display enumeration. The Windows GitHub Actions workflow runs it against the build and installed copy, exercises silent installation and uninstallation and uploads both binaries. A successful tag build publishes a [GitHub Release](https://github.com/getfers/macOS-for-Windows/releases). Build logs are available in [Actions](https://github.com/getfers/macOS-for-Windows/actions/workflows/build.yml).

On an interactive Windows 11 desktop, verify mixed-DPI displays, a display disconnect, fullscreen enter/leave, pin/drop/reload and supported media-player controls. Compare all monitors' taskbar visibility and work areas before launch and after both graceful and forced UI-process exit. A hosted build cannot establish physical refresh cadence, the visual result of acrylic or a working-set ceiling on another GPU.

To run the interactive regression check, close any running instance, leave the pointer away from the Island, and run the following command. The script starts two short sessions on your current desktop. It checks fullscreen launcher placement, background dismissal and the Island's compact, player and square artwork modes, records CPU time and working sets, and compares Explorer's state after a graceful exit and a forced UI-process exit. The recovery process must exit in both cases. Add `-TestTrayOverflow` on a desktop with hidden notification icons to check that the glass tray opens and closes while the taskbar and native flyout stay hidden.

```powershell
./tests/Session.ps1 -Executable ./build/Release/macOS-for-Windows.exe
```

### Primary-display glass check in version 1.0.5

On a 1920 × 1080 primary display at 96 DPI, eight-pixel black and white stripes measured 255 levels of contrast before the launcher opened and less than one level through its top glass margin. Changing the stripes to red changed that sample from RGB (77, 77, 76) to (155, 31, 31). This checks both blur and live transmission of background color. The HWND corner was outside the input region. An adjacent white pixel dimmed to 230 when the panel appeared.

### Measurements for version 1.0.0

Two 1920 × 1080 displays ran at 96 DPI, with the secondary display at negative X. Both taskbars disappeared and both work areas grew by 48 physical pixels. Taskbar visibility and both work rectangles matched the original snapshots after graceful exit and forced termination of the UI process. The Island expanded and collapsed in both sessions.

The UI requests a 38 MiB resident working-set limit and the recovery process requests 8 MiB. These limits apply throughout their lifetimes. Windows can page out cold code and data. A system policy may decline the request. The session test checks the observed sum against 50,000,000 bytes. [Windows working-set limits](https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-setprocessworkingsetsizeex)

The two processes used **44.9 MiB total resident working set** in both samples, including shared pages. Their combined private working sets were 10.7–11.2 MiB. Private committed memory was higher, 60.7–65.2 MiB. The resident limit applies to physical process working sets and excludes GPU allocations and DWM. Over two eight-second samples after startup, CPU time was 2.34–3.71% of one logical processor (about 0.15–0.23% of this 16-processor system).

On the 165 Hz primary display, a DXGI Desktop Duplication probe compared the Island's pixel rectangle across four open/close transitions. It observed 64–68 distinct images per transition, with median intervals of 6.02–6.19 ms. This measures visible updates on that display. Mixed physical DPI and live hot-plug remain hardware verification items.

## Source layout

| Module | Responsibility |
| --- | --- |
| MonitorManager | Monitor bounds, work areas, effective DPI and fullscreen detection |
| TaskbarController | Recovery handshake, taskbar visibility and work-area restoration |
| WindowTracker | Out-of-context WinEvents, window filtering and grouping |
| Renderer / Overlay | Device resources, cached icons, compositor animations, widgets and hit testing |
| WindowAnimator | Snapshot deformation between visible windows and Dock tiles, with DWM thumbnail fallback |
| Launcher | AppsFolder enumeration, search, launch and compositor fade |
| Media | Event-driven C++/WinRT media sessions, bounded artwork reads and endpoint volume |
| Config / main | Preferences, tray, hotkey, display reconciliation and process lifetime |

The Dock caret opens a glass tray panel. The panel reads live UI Automation entries and legacy Explorer notification toolbars where available. On newer Windows versions it also lists running apps from Explorer notification metadata. These fallback rows can activate a visible app window, while their native icon menus require a live UI Automation or toolbar entry. The notification bell shows an unread dot when Explorer exposes unread status through accessibility. Physical Win keys are reserved for the launcher during the session, including native Win-key shortcuts. The glass notification panel opens the system notification centre. Opening, minimizing and restoring use 50 projected strips of a transient window snapshot. The Dock starts PrintWindow before minimizing on a direct click and can reuse the most recent minimized snapshot for a reverse transition. Unavailable snapshots fall back to a DWM thumbnail or the native system transition. Windows owns the timing of external minimize and show events, so the real window can already be visible or hidden when the animation starts. After Windows destroys a source, a translucent outline at its last active-monitor bounds shrinks to 92% and fades over 160 ms. Windows owns its underlying window transitions.
