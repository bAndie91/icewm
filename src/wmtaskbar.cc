/*
 * IceWM
 *
 * Copyright (C) 1997-2002 Marko Macek
 *
 * TaskBar
 */

#include "config.h"
#include "wmtaskbar.h"
#include "wmframe.h"
#include "wmmgr.h"
#include "wmconfig.h"
#include "wmprog.h"
#include "wmwinmenu.h"
#include "wmapp.h"
#include "wmwinlist.h"
#include <unistd.h>

#include "aaddressbar.h"
#include "aclock.h"
#include "akeyboard.h"
#include "acpustatus.h"
#include "amemstatus.h"
#include "apppstatus.h"
#include "amailbox.h"
#include "objbar.h"
#include "objbutton.h"
#include "atasks.h"
#include "atray.h"
#include "aworkspaces.h"
#include "yxtray.h"
#include "prefs.h"
#include "yprefs.h"
#include "wpixmaps.h"
#include "aapm.h"

#include "intl.h"

TaskBar *taskBar;
YArray<TaskBar*> taskBars;

YColorName taskBarBg(&clrDefaultTaskBar);

EdgeTrigger::EdgeTrigger(TaskBar *owner):
    fTaskBar(owner),
    fHideOrShow(Hide)
{
    setStyle(wsOverrideRedirect | wsInputOnly);
    setPointer(YWMApp::leftPointer);
    setDND(enabled());
    setTitle("IceEdge");
}

EdgeTrigger::~EdgeTrigger() {
}

void EdgeTrigger::startTimer(HideOrShow show) {
    fHideOrShow = show;
    long delay = max(10, show ? autoShowDelay : autoHideDelay);
    fAutoHideTimer->setTimer(delay, this, true);
}

void EdgeTrigger::stopTimer() {
    fHideOrShow = Hide;
    fAutoHideTimer = null;
}

bool EdgeTrigger::enabled() {
    return (taskBarAutoHide | (taskBarFullscreenAutoShow & !taskBarKeepBelow));
}

void EdgeTrigger::show(bool enable) {
    bool enabled(this->enabled());
    if (enable && enabled) {
        YWindow::show();
    } else {
        YWindow::hide();
        if (enabled && !fTaskBar->isCollapsed()) {
            startTimer();
        }
    }
}

void EdgeTrigger::handleCrossing(const XCrossingEvent &crossing) {
    if (crossing.type == EnterNotify /* && crossing.mode != NotifyNormal */) {
        unsigned long last = YWindow::getLastEnterNotifySerial();
        if ((crossing.serial != last && crossing.serial != last + 1) ||
            (crossing.mode == NotifyNormal && crossing.detail == NotifyAncestor)) {
            MSG(("enter notify %d %d", crossing.mode, crossing.detail));
            startTimer(Show);
        }
    } else if (crossing.type == LeaveNotify /* && crossing.mode != NotifyNormal */) {
        MSG(("leave notify"));
        stopTimer();
    }
}

void EdgeTrigger::handleDNDEnter() {
    startTimer(Show);
}

void EdgeTrigger::handleDNDLeave() {
    startTimer();
}

bool EdgeTrigger::handleTimer(YTimer *t) {
    MSG(("taskbar handle timer"));
    return fTaskBar->autoTimer(fHideOrShow);
}

// Monitors are told apart by the name of their XRandR output, or else by index.
static Atom monitorAtom(int screen) {
    char name[128];
    if (desktop->screenName(screen, name, sizeof name) == false)
        snprintf(name, sizeof name, "screen%d", screen);
    return xapp->atom(name);
}

TaskBar::TaskBar(IApp *app, YWindow *aParent, YActionListener *wmActionListener, YSMListener *smActionListener, int screen):
    YFrameClient(aParent, nullptr, None),
    fScreen(screen),
    fMonitor(monitorAtom(screen)),
    fSurface(taskBarBg, taskbackPixmap, taskbackPixbuf),
    fTasks(nullptr),
    fCollapseButton(nullptr),
    fWindowTray(nullptr),
    fKeyboardStatus(nullptr),
    fMailBoxControl(nullptr),
    fMEMStatus(nullptr),
    fCPUStatus(nullptr),
    fApm(nullptr),
    fNetStatus(nullptr),
    fObjectBar(nullptr),
    fApplications(nullptr),
    fWinList(nullptr),
    fShowDesktop(nullptr),
    fAddressBar(nullptr),
    fWorkspaces(nullptr),
    fDesktopTray(nullptr),
    fEdgeTrigger(nullptr),
    wmActionListener(wmActionListener),
    smActionListener(smActionListener),
    app(app),
    fIsHidden(taskBarAutoHide),
    fFullscreen(false),
    fIsCollapsed(false),
    fMenuShown(false),
    fNeedRelayout(true),
    fButtonUpdate(false),
    fWorkspacesUpdate(false)
{
    taskBars.append(this);
    // Compatibility shim: `taskBar` still means "the one taskbar" for the
    // many call sites not yet updated to iterate `taskBars`/pick by screen.
    // Prefer the primary-screen instance when there's a choice; otherwise
    // (or if this is the only one so far) fall back to whichever was
    // constructed, matching pre-multi-taskbar behavior when there's just one.
    if (taskBar == nullptr || fScreen == xineramaPrimaryScreen)
        taskBar = this;

    addStyle(wsDesktopAware | wsTakeFocus | wsNoExpose);
    setWinHintsHint(WinHintsSkipFocus |
                    WinHintsSkipWindowMenu |
                    WinHintsSkipTaskBar);

    setWorkspaceHint(AllWorkspaces);
    updateWinLayer();
    Atom protocols[2] = {
      _XA_WM_DELETE_WINDOW,
      _XA_WM_TAKE_FOCUS
    };
    XSetWMProtocols(xapp->display(), handle(), protocols, 2);
    XWMHints wmhints = { InputHint, False, };
    ClassHint clhint("icewm", "TaskBar");
    YTextProperty text("TaskBar");
    XSetWMProperties(xapp->display(), handle(), &text, &text,
                     nullptr, 0, nullptr, &wmhints, &clhint);
    setNetPid();

    setMwmHints(MwmHints(
       MWM_HINTS_FUNCTIONS | MWM_HINTS_DECORATIONS,
       MWM_FUNC_MOVE));
    setFrameState(NormalState);
    setPointer(YWMApp::leftPointer);
    setDND(true);

    fEdgeTrigger = new EdgeTrigger(this);

    initApplets();

    MSG(("taskbar"));
}

TaskBar::~TaskBar() {
    detachDesktopTray();
    delete fEdgeTrigger; fEdgeTrigger = nullptr;
    delete fClock; fClock = nullptr;
    delete fKeyboardStatus; fKeyboardStatus = nullptr;
    delete fMailBoxControl; fMailBoxControl = nullptr;
#ifdef MEM_STATES
    delete fMEMStatus; fMEMStatus = nullptr;
#endif
    delete fWinList; fWinList = nullptr;
    delete fApplications; fApplications = nullptr;
    delete fObjectBar; fObjectBar = nullptr;
    delete fWorkspaces; fWorkspaces = nullptr;
#ifdef MAX_ACPI_BATTERY_NUM
    delete fApm; fApm = nullptr;
#endif
#ifdef IWM_STATES
    delete fCPUStatus; fCPUStatus = nullptr;
#endif
    delete fNetStatus; fNetStatus = nullptr;
    delete fAddressBar; fAddressBar = nullptr;
    delete fTasks; fTasks = nullptr;
    delete fWindowTray; fWindowTray = nullptr;
    delete fCollapseButton; fCollapseButton = nullptr;
    delete fShowDesktop; fShowDesktop = nullptr;
    xapp->dropClipboard();

    for (int i = 0; i < taskBars.getCount(); ++i) {
        if (taskBars[i] == this) {
            taskBars.remove(i);
            break;
        }
    }
    if (taskBar == this)
        taskBar = taskBars.nonempty() ? taskBars[0] : nullptr;

    MSG(("taskBar delete"));
}

void TaskBar::workspacesRepaintAll(long workspace) {
    for (int i = 0; i < taskBars.getCount(); ++i)
        taskBars[i]->workspacesRepaint(workspace);
}

void TaskBar::workspacesUpdateButtonsAll() {
    for (int i = 0; i < taskBars.getCount(); ++i)
        taskBars[i]->workspacesUpdateButtons();
}

void TaskBar::workspacesRelabelButtonsAll() {
    for (int i = 0; i < taskBars.getCount(); ++i)
        taskBars[i]->workspacesRelabelButtons();
}

void TaskBar::setWorkspaceActiveAll(long workspace, bool active) {
    for (int i = 0; i < taskBars.getCount(); ++i)
        taskBars[i]->setWorkspaceActive(workspace, active);
}

void TaskBar::updateFullscreenAll() {
    for (int i = 0; i < taskBars.getCount(); ++i)
        taskBars[i]->updateFullscreen();
}

void TaskBar::relayoutAll() {
    for (int i = 0; i < taskBars.getCount(); ++i)
        taskBars[i]->relayout();
}

void TaskBar::relayoutNowAll() {
    for (int i = 0; i < taskBars.getCount(); ++i)
        taskBars[i]->relayoutNow();
}

void TaskBar::refreshAll() {
    for (int i = 0; i < taskBars.getCount(); ++i)
        taskBars[i]->refresh();
}

void TaskBar::updateLocationAll() {
    for (int i = 0; i < taskBars.getCount(); ++i)
        taskBars[i]->updateLocation();
}

void TaskBar::initToolbarAll() {
    for (int i = 0; i < taskBars.getCount(); ++i)
        taskBars[i]->initToolbar();
}

void TaskBar::handleCollapseButtonAll() {
    for (int i = 0; i < taskBars.getCount(); ++i)
        taskBars[i]->handleCollapseButton();
}

void TaskBar::keyboardUpdateAll(mstring keyboard) {
    for (int i = 0; i < taskBars.getCount(); ++i)
        taskBars[i]->keyboardUpdate(keyboard);
}

void TaskBar::showAddressBarOnHost() {
    TaskBar* host = nullptr;
    for (int i = 0; i < taskBars.getCount() && !host; ++i)
        if (taskBars[i]->fAddressBar)
            host = taskBars[i];
    if (host == nullptr)
        host = taskBar;
    if (host)
        host->showAddressBar();
}

// The saved task order is a list of records, one per monitor: the atom of
// the monitor's name, the number of windows and the windows in button order.
static YArray<Atom> taskOrderSaved;
static bool taskOrderReady;

// Find the next well formed record at `at` and move past it.
static bool nextOrder(const YArray<Atom>& order, int& at, int& count) {
    if (at + 2 > order.getCount())
        return false;
    count = int(order[at + 1]);
    if (count < 0 || count > order.getCount() - at - 2)
        return false;
    at += 2;
    return true;
}

static bool sameOrder(const YArray<Atom>& one, const YArray<Atom>& two) {
    if (one.getCount() != two.getCount())
        return false;
    for (int i = 0; i < one.getCount(); ++i)
        if (one[i] != two[i])
            return false;
    return true;
}

void TaskBar::saveTaskOrder() {
    if (taskOrderReady == false)
        return;

    YArray<Atom> order;
    for (int i = 0; i < taskBars.getCount(); ++i) {
        if (taskBars[i]->taskPane()) {
            order += taskBars[i]->fMonitor;
            taskBars[i]->taskPane()->saveOrder(order);
        }
    }

    // Keep the order of monitors that are gone for when they come back.
    const int mine = order.getCount();
    for (int at = 0, count; nextOrder(taskOrderSaved, at, count); at += count) {
        bool present = false;
        for (int k = 0; k < mine && !present; k += 2 + int(order[k + 1]))
            present = (order[k] == taskOrderSaved[at - 2]);
        if (present == false) {
            for (int k = at - 2; k < at + count; ++k)
                order += taskOrderSaved[k];
        }
    }

    if (sameOrder(order, taskOrderSaved) == false) {
        if (order.nonempty()) {
            desktop->setProperty(_XA_ICEWM_TASK_ORDER, XA_CARDINAL,
                                 &*order, order.getCount());
        }
        taskOrderSaved.swap(order);
    }
}

void TaskBar::restoreTaskOrder() {
    taskOrderSaved.clear();
    YProperty prop(desktop, _XA_ICEWM_TASK_ORDER, F32, 8192, XA_CARDINAL);
    for (int i = 0; prop && i < int(prop.size()); ++i) {
        taskOrderSaved += Atom(prop[i]);
    }

    // A monitor without a record starts with the one of the first bar.
    for (int i = 0; i < taskBars.getCount(); ++i) {
        TaskBar* bar = taskBars[i];
        int found = -1, first = -1, count = 0;
        for (int at = 0; nextOrder(taskOrderSaved, at, count); at += count) {
            if (first < 0)
                first = at;
            if (found < 0 && taskOrderSaved[at - 2] == bar->fMonitor)
                found = at;
        }
        if (found < 0)
            found = first;
        if (found >= 0 && bar->taskPane()) {
            count = int(taskOrderSaved[found - 1]);
            bar->taskPane()->restoreOrder(&taskOrderSaved[found], count);
        }
    }
    taskOrderReady = true;
}

void TaskBar::holdTaskOrder() {
    taskOrderReady = false;
}

void TaskBar::detachDesktopTrayAll() {
    for (int i = 0; i < taskBars.getCount(); ++i)
        taskBars[i]->detachDesktopTray();
}

bool TaskBar::windowTrayRequestDockAny(Window w) {
    for (int i = 0; i < taskBars.getCount(); ++i)
        if (taskBars[i]->windowTrayRequestDock(w))
            return true;
    return false;
}

TaskBar* TaskBar::onScreen(int screen) {
    for (int i = 0; i < taskBars.getCount(); ++i)
        if (taskBars[i]->fScreen == screen)
            return taskBars[i];
    return nullptr;
}

TaskBar* TaskBar::whichTaskBar(const YFrameClient* client) {
    for (int i = 0; i < taskBars.getCount(); ++i)
        if (static_cast<const YFrameClient*>(taskBars[i]) == client)
            return taskBars[i];
    return nullptr;
}

static void computeTaskBarSignature(YArray<int>& sig) {
    const int primary = xineramaPrimaryScreen;
    sig.append(taskBarShowOnAllMonitors ? desktop->getScreenCount() : 1);
    sig.append(primary);
    if (taskBarShowOnAllMonitors) {
        const char* prefs[] = {
            taskBarMailboxScreen, taskBarCPUStatusScreen,
            taskBarMEMStatusScreen, taskBarNetStatusScreen,
            taskBarAPMScreen, taskBarKeyboardScreen,
            taskBarSystemTrayScreen, taskBarAddressBarScreen,
        };
        for (const char* pref : prefs)
            sig.append(desktop->screenFromDescriptor(pref, primary));
    }
}

static YArray<int> taskBarSignature;

void TaskBar::recordSignature() {
    taskBarSignature.clear();
    computeTaskBarSignature(taskBarSignature);
}

bool TaskBar::needsRebuild() {
    YArray<int> now;
    computeTaskBarSignature(now);
    if (now.getCount() != taskBarSignature.getCount())
        return true;
    for (int i = 0; i < now.getCount(); ++i)
        if (now[i] != taskBarSignature[i])
            return true;
    return false;
}

bool TaskBar::hostsSingleton(const char* screenPref) const {
    if (!taskBarShowOnAllMonitors)
        return true;
    return fScreen == desktop->screenFromDescriptor(screenPref,
                                                      xineramaPrimaryScreen);
}

class TaskBarMenu : public YMenu {
public:
    void updatePopup() {
        if (0 < itemCount())
            return;

        setActionListener(taskBar);
        // TRANSLATORS: This appears in a group with others items, so please make the hotkeys unique in the set: # T_ile Horizontally, Ca_scade, _Arrange, _Minimize All, _Hide All, _Undo, Arrange _Icons, _Windows, _Refresh, _About, _Logout
        addItem(_("Tile _Vertically"), -2, gKeySysTileVertical.name, actionTileVertical);
        // TRANSLATORS: This appears in a group with others items, so please make the hotkeys unique in the set: # T_ile Horizontally, Ca_scade, _Arrange, _Minimize All, _Hide All, _Undo, Arrange _Icons, _Windows, _Refresh, _About, _Logout
        addItem(_("T_ile Horizontally"), -2, gKeySysTileHorizontal.name, actionTileHorizontal);
        // TRANSLATORS: This appears in a group with others items, so please make the hotkeys unique in the set: # T_ile Horizontally, Ca_scade, _Arrange, _Minimize All, _Hide All, _Undo, Arrange _Icons, _Windows, _Refresh, _About, _Logout
        addItem(_("Ca_scade"), -2, gKeySysCascade.name, actionCascade);
        // TRANSLATORS: This appears in a group with others items, so please make the hotkeys unique in the set: # T_ile Horizontally, Ca_scade, _Arrange, _Minimize All, _Hide All, _Undo, Arrange _Icons, _Windows, _Refresh, _About, _Logout
        addItem(_("_Arrange"), -2, gKeySysArrange.name, actionArrange);
        // TRANSLATORS: This appears in a group with others items, so please make the hotkeys unique in the set: # T_ile Horizontally, Ca_scade, _Arrange, _Minimize All, _Hide All, _Undo, Arrange _Icons, _Windows, _Refresh, _About, _Logout
        addItem(_("_Minimize All"), -2, gKeySysMinimizeAll.name, actionMinimizeAll);
        // TRANSLATORS: This appears in a group with others items, so please make the hotkeys unique in the set: # T_ile Horizontally, Ca_scade, _Arrange, _Minimize All, _Hide All, _Undo, Arrange _Icons, _Windows, _Refresh, _About, _Logout
        addItem(_("_Hide All"), -2, gKeySysHideAll.name, actionHideAll);
        // TRANSLATORS: This appears in a group with others items, so please make the hotkeys unique in the set: # T_ile Horizontally, Ca_scade, _Arrange, _Minimize All, _Hide All, _Undo, Arrange _Icons, _Windows, _Refresh, _About, _Logout
        addItem(_("_Undo"), -2, gKeySysUndoArrange.name, actionUndoArrange);
        if (minimizeToDesktop)
        // TRANSLATORS: This appears in a group with others items, so please make the hotkeys unique in the set: # T_ile Horizontally, Ca_scade, _Arrange, _Minimize All, _Hide All, _Undo, Arrange _Icons, _Windows, _Refresh, _About, _Logout
            addItem(_("Arrange _Icons"), -2, gKeySysArrangeIcons.name, actionArrangeIcons);
        addSeparator();
        // TRANSLATORS: This appears in a group with others items, so please make the hotkeys unique in the set: # T_ile Horizontally, Ca_scade, _Arrange, _Minimize All, _Hide All, _Undo, Arrange _Icons, _Windows, _Refresh, _About, _Logout
        addItem(_("_Windows"), -2, actionWindowList, windowListMenu);
        addSeparator();
        // TRANSLATORS: This appears in a group with others items, so please make the hotkeys unique in the set: # T_ile Horizontally, Ca_scade, _Arrange, _Minimize All, _Hide All, _Undo, Arrange _Icons, _Windows, _Refresh, _About, _Logout
        addItem(_("_Refresh"), -2, null, actionRefresh);
        // TRANSLATORS: This appears in a group with others items, so please make the hotkeys unique in the set: # T_ile Horizontally, Ca_scade, _Arrange, _Minimize All, _Hide All, _Undo, Arrange _Icons, _Windows, _Refresh, _About, _Logout
        addItem(_("_About"), -2, actionAbout, nullptr);
        if (showLogoutMenu) {
            addSeparator();
            if (showLogoutSubMenu)
        // TRANSLATORS: This appears in a group with others items, so please make the hotkeys unique in the set: # T_ile Horizontally, Ca_scade, _Arrange, _Minimize All, _Hide All, _Undo, Arrange _Icons, _Windows, _Refresh, _About, _Logout
                addItem(_("_Logout..."), -2, actionLogout, logoutMenu);
            else
                addItem(_("_Logout..."), -2, null, actionLogout);
        }

        setTitle("IceMenu");
        setClassHint("icemenu", "TaskBar");
        setNetWindowType(_XA_NET_WM_WINDOW_TYPE_POPUP_MENU);
    }
};

void TaskBar::initApplets() {
#ifdef MEM_STATES
    if (taskBarShowMEMStatus && hostsSingleton(taskBarMEMStatusScreen))
        fMEMStatus = new MEMStatus(this, this);
    else
        fMEMStatus = nullptr;
#endif

#ifdef IWM_STATES
    if (taskBarShowCPUStatus && hostsSingleton(taskBarCPUStatusScreen))
        fCPUStatus = new CPUStatusControl(smActionListener, this, this);
    else
        fCPUStatus = nullptr;
#endif

    if (taskBarShowNetStatus && hostsSingleton(taskBarNetStatusScreen))
        fNetStatus = new NetStatusControl(app, smActionListener, this, this);
    else
        fNetStatus = nullptr;

    if (taskBarShowClock)
        fClock = new ClockSet(smActionListener, this, this);
    else
        fClock = nullptr;

#ifdef MAX_ACPI_BATTERY_NUM
    bool hostsApm = hostsSingleton(taskBarAPMScreen);
    if (hostsApm && taskBarShowApm && (access(APMDEV, 0) == 0 ||
                           access("/sys/class/power_supply", 0) == 0 ||
                           access("/proc/acpi", 0) == 0 ||
                           access("/dev/acpi", 0) == 0 ||
                           access("/proc/pmu", R_OK|X_OK) == 0))
    {
        fApm = new YApm(this);
        fApm->setTitle("IceAPM");
    }
    else if (hostsApm && !taskBarShowApm && taskBarShowApmAuto)
    {
        fApm = new YApm(this, true);
        if ( ! fApm->hasBatteries()) {
                delete fApm;
                fApm = nullptr;
        }
        else fApm->setTitle("IceAPM");
    }
    else
        fApm = nullptr;
#endif

    if (taskBarShowCollapseButton) {
        fCollapseButton = new ObjectButton(this, actionCollapseTaskbar);
        if (fCollapseButton) {
            ref<YImage> image = leftToRight
                              ? taskbarCollapseImage : taskbarExpandImage;
            if (image != null) {
                fCollapseButton->setImage(image);
            } else {
                fCollapseButton->setText(leftToRight ? ">" : "<");
            }
            fCollapseButton->setActionListener(this);
            fCollapseButton->setToolTip(_("Hide Taskbar"));
            fCollapseButton->setTitle("Collapse");
        }
    } else
        fCollapseButton = nullptr;

    if (taskBarShowMailboxStatus && hostsSingleton(taskBarMailboxScreen)) {
        fMailBoxControl = new MailBoxControl(app, smActionListener, this, this);
    } else
        fMailBoxControl = nullptr;

    if (taskBarShowKeyboard && configKeyboards.nonempty() && hostsSingleton(taskBarKeyboardScreen)) {
        fKeyboardStatus = new KeyboardStatus(app, this, this);
    } else
        fKeyboardStatus = nullptr;

    if (taskBarShowStartMenu) {
        class LazyRootMenu : public LazyMenu {
            YMenu* ymenu() { return rootMenu; }
        };
        fApplications = new ObjectButton(this, new LazyRootMenu);
        fApplications->setActionListener(this);
        fApplications->setImage(taskbarStartImage);
        fApplications->setToolTip(_("Favorite Applications"));
        fApplications->setTitle("TaskBarMenu");
        fApplications->realize();
    } else
        fApplications = nullptr;

    initToolbar();

    if (taskBarShowWindowListMenu) {
        class LazyWindowListMenu : public LazyMenu {
            YMenu* ymenu() { return windowListMenu; }
        };
        fWinList = new ObjectButton(this, new LazyWindowListMenu);
        fWinList->setImage(taskbarWindowsImage);
        fWinList->setActionListener(this);
        fWinList->setToolTip(_("Window List Menu"));
        fWinList->setTitle("ShowWindowList");
        fWinList->realize();
    } else
        fWinList = nullptr;
    if (taskBarShowShowDesktopButton) {
        fShowDesktop = new ObjectButton(this, actionShowDesktop);
        fShowDesktop->setText("__");
        fShowDesktop->setImage(taskbarShowDesktopImage);
        fShowDesktop->setActionListener(this);
        fShowDesktop->setToolTip(_("Show Desktop"));
        fShowDesktop->setTitle("ShowDesktop");
        fShowDesktop->realize();
    }

    unsigned tall = 1;
    if (taskBarDoubleHeight == false) {
        for (YWindow* w = firstWindow(); w; w = w->nextSibling())
            tall = max(tall, w->height());
    }
    fWorkspaces = taskBarShowWorkspaces
                ? new WorkspacesPane(this, tall)
                : new AWorkspaces(this);
    fWorkspaces->setTitle("Workspaces");

    if (enableAddressBar && hostsSingleton(taskBarAddressBarScreen)) {
        fAddressBar = new AddressBar(app, this);
        fAddressBar->setTitle("AddressBar");
    }
    if (taskBarShowWindows) {
        fTasks = new TaskPane(this, this);
        fTasks->setTitle("TaskPane");
    } else
        fTasks = nullptr;
    if (taskBarShowTray) {
        fWindowTray = new TrayPane(this, this);
        fWindowTray->setTitle("TrayPane");
    } else
        fWindowTray = nullptr;

    if (taskBarEnableSystemTray && hostsSingleton(taskBarSystemTrayScreen)) {
        const char atomstr[] =
#ifdef CONFIG_EXTERNAL_TRAY
                   "_ICEWM_INTTRAY_S"
#else
                   "_NET_SYSTEM_TRAY_S"
#endif
                   ;
        YAtom trayatom(atomstr, true);
        bool isInternal = ('I' == atomstr[1]);

        fDesktopTray = new YXTray(this, isInternal, trayatom,
                                  this, trayDrawBevel);
        fDesktopTray->setTitle("SystemTray");
        fDesktopTray->relayout();
    } else {
        fDesktopTray = nullptr;
        updateLocation();
    }

    if (fCollapseButton) {
        fCollapseButton->realize();
        fCollapseButton->raise();
    }
}

void TaskBar::initToolbar() {
    bool reuse = (fObjectBar != nullptr);
    if (reuse) {
        fObjectBar->discard();
    } else {
        fObjectBar = new ObjectBar(this);
    }
    if (fObjectBar) {
        upath path = app->findConfigFile("toolbar");
        if (path != null) {
            MenuLoader(app, smActionListener, wmActionListener)
            .loadMenus(path, fObjectBar);
        }
        if (fObjectBar->isEmpty()) {
            delete fObjectBar; fObjectBar = nullptr;
        }
        else if (reuse) {
            relayout();
        }
        else {
            fObjectBar->setTitle("IceToolbar");
        }
    }
}

void TaskBar::trayChanged() {
    relayout();
}

struct LayoutInfo {
    YWindow *w;
    bool left;
    bool row; // 0 = bottom, 1 = top
    bool show;
    bool expand;
    short pre, post;

    LayoutInfo() :
        w(nullptr), left(false), row(false), show(false),
        expand(false), pre(0), post(0) {}
    LayoutInfo(YWindow *w, bool l, bool r, bool s, bool e, short p, short o) :
        w(w), left(l), row(r), show(s), expand(e), pre(p), post(o) {}
};

void TaskBar::updateLayout(unsigned &size_w, unsigned &size_h) {
    enum { Over, Here };
    enum { Bot, Top };
    enum { Same, Show };
    enum { Keep, Grow };
    LayoutInfo nw;
    YArray<LayoutInfo> wlist(16);

    bool issue314 = taskBarAtTop;
    nw = LayoutInfo( fApplications, Here, issue314, Show, Grow, 0, 0 );
    wlist.append(nw);
    if (taskBarShowShowDesktopButton == 1) {
        nw = LayoutInfo( fShowDesktop, Here, !issue314, Show, Grow, 0, 0 );
        wlist.append(nw);
    }
    nw = LayoutInfo( fWinList, Here, !issue314, Show, Grow, 0, 0 );
    wlist.append(nw);
    nw = LayoutInfo( fObjectBar, Here, Top, Show, Grow, 4, 0 );
    wlist.append(nw);
    nw = LayoutInfo( fCollapseButton, Over, Bot, Show, Grow, 0, 2 );
    wlist.append(nw);
    nw = LayoutInfo( fWorkspaces, taskBarWorkspacesLeft,
                     taskBarDoubleHeight && taskBarWorkspacesTop,
                     taskBarShowWorkspaces && workspaceCount > 0,
                     Grow, 4, 4 );
    wlist.append(nw);

    if (taskBarShowShowDesktopButton == 2) {
        nw = LayoutInfo( fShowDesktop, Over, Top, Show, Grow, 1, 1);
        wlist.append(nw);
    }

    if (fClock) {
        for (YClock* clock : *fClock) {
            wlist += LayoutInfo( clock, Over, Top, Same, Keep, 2, 2 );
        }
    }

    if (fMailBoxControl) {
        for (auto m = fMailBoxControl->iterator(); ++m; ) {
            nw = LayoutInfo( *m, Over, Top, Show, Keep, 1, 1 );
            wlist.append(nw);
        }
    }
    if (fKeyboardStatus) {
        nw = LayoutInfo( fKeyboardStatus, Over, Top, Show, Keep, 1, 1 );
        wlist.append(nw);
    }

#ifdef IWM_STATES
    if (fCPUStatus) {
        auto it = fCPUStatus->getIterator();
        while (++it)
        {
            nw = LayoutInfo(*it, Over, Top, Show, Keep, 2, 2 );
            wlist.append(nw);
        }
    }
#endif

#ifdef MEM_STATES
    nw = LayoutInfo( fMEMStatus, Over, Top, Same, Keep, 2, 2 );
    wlist.append(nw);
#endif

    if (fNetStatus) {
        auto it = fNetStatus->getIterator();
        while (++it)
        {
            if (*it != 0) {
                nw = LayoutInfo(*it, Over, Top, Same, Keep, 2, 2 );
                wlist.append(nw);
            }
        }
    }
#ifdef MAX_ACPI_BATTERY_NUM
    nw = LayoutInfo( fApm, Over, Top, Show, Keep, 0, 2 );
    wlist.append(nw);
#endif
    nw = LayoutInfo( fDesktopTray, Over, Top, Show, Keep, 1, 1 );
    wlist.append(nw);
    nw = LayoutInfo( fWindowTray, Over, Bot, Show, Grow, 1, 1 );
    wlist.append(nw);
    const int wcount = wlist.getCount();

    int y[2] = { 0, 0 };
    unsigned h[2] = { 0, 0 };
    int left[2] = { 0, 0 };
    int right[2] = { 0, 0 };

    if (!taskBarDoubleHeight)
        for (int i = 0; i < wcount; i++)
            wlist[i].row = false;
    for (int i = 0; i < wcount; i++) {
        if (wlist[i].w) {
            if (h[wlist[i].row] < wlist[i].w->height())
                h[wlist[i].row] = wlist[i].w->height();
        }
    }

    const unsigned dw = desktop->getScreenGeometry(fScreen).width();
    const unsigned tw = (dw * unsigned(taskBarWidthPercentage)) / 100U;
    unsigned w = tw;

    if (taskBarAtTop) { // !!! for now
        y[1] = 0;
        y[0] = h[1] + y[1];
#if 0
        y[0] = 0;
        if (fIsHidden)
            y[0]++;
        y[1] = h[0] + y[0];
#endif
    } else {
        y[1] = 1;
        y[0] = h[1] + y[1];
    }

    right[0] = w;
    right[1] = w;
    if (taskBarShowWindows && fTasks != nullptr) {
        h[0] = max(h[0], max(YIcon::smallSize() + 8, fTasks->maxHeight()));
    }

    for (int i = 0; i < wcount; i++) {
        if (!wlist[i].w)
            continue;
        if (!wlist[i].show && !wlist[i].w->visible())
            continue;

        int xx = 0;
        int yy = 0;
        int ww = wlist[i].w->width();
        int hh = h[wlist[i].row];

        if (wlist[i].expand) {
            yy = y[wlist[i].row];
        } else {
            hh = wlist[i].w->height();
            yy = y[wlist[i].row] + (h[wlist[i].row] - wlist[i].w->height()) / 2;
        }

        if (wlist[i].left) {
            xx = left[wlist[i].row] + wlist[i].pre;

            left[wlist[i].row] += ww + wlist[i].pre + wlist[i].post;
        } else {
            xx = right[wlist[i].row] - ww - wlist[i].pre;

            right[wlist[i].row] -= ww + wlist[i].pre + wlist[i].post;
        }
        YRect r(xx, yy, ww, hh);
        // if we are near the corner, move this one bit, so
        // that mouse events at the edge go to that window.
        if (w - 1 == r.xx + r.ww)
            r.xx++;

        if (rightToLeft) {
            r.xx = w - r.xx - r.ww;
        }
        wlist[i].w->setGeometry(r);
        if (wlist[i].show)
            wlist[i].w->show();
        int more = int(wlist[i].w->width()) - ww;
        if (more > 0) {
            if (wlist[i].left)
                left[wlist[i].row] += more;
            else
                right[wlist[i].row] -= more;
        }
    }

    wlist.clear();
    /* ----------------------------------------------------------------- */

    if (taskBarShowWindows && fTasks) {
        fTasks->hide();
        YRect r(left[0], y[0], unsigned(max(1, right[0] - left[0])), h[0]);
        if (rightToLeft) {
            r.xx = w - r.xx - r.ww;
        }
        fTasks->setGeometry(r);
        fTasks->show();
        fTasks->relayout();
    }
    if (fAddressBar) {
        int row = taskBarDoubleHeight;
        int wid = right[row] - left[row];
        if (wid < 1)
            wid = max(1, int(tw) - left[row]);
        YRect r(left[row], y[row] + 2, unsigned(wid), h[row] - 4);
        if (rightToLeft) {
            r.xx = w - r.xx - r.ww;
        }
        fAddressBar->setGeometry(r);
        if (::showAddressBar) {
            if (taskBarDoubleHeight || !taskBarShowWindows) {
                fAddressBar->raise();
                fAddressBar->show();
            }
        }
    }

    size_w = w;
    size_h = h[0] + h[1] + 1;
}

void TaskBar::relayoutNow() {
    if (fUpdates.nonempty()) {
        for (int i = fUpdates.getCount(); --i >= 0; ) {
            if (i < fUpdates.getCount() && fUpdates[i]) {
                fUpdates[i]->updateAppStatus();
            }
        }
        fUpdates.clear();
    }
    if (windowTrayPane())
        windowTrayPane()->relayoutNow();
    if (fNeedRelayout) {
        updateLocation();
    }
    if (taskPane())
        taskPane()->relayout();
    if (fButtonUpdate) {
        fButtonUpdate = false;
        buttonUpdate();
    }
    if (fWorkspacesUpdate) {
        fWorkspacesUpdate = false;
        fWorkspaces->repaint();
    }
}

void TaskBar::updateFullscreen() {
    bool fullscreen = manager->getFocus() &&
                      manager->getFocus()->isFullscreen() &&
                      manager->getFocus()->visible();
    if (fFullscreen != fullscreen) {
        fFullscreen = fullscreen;
        if (fFullscreen == false)
            updateWinLayer();
        fEdgeTrigger->show((fFullscreen | fIsHidden) && !fIsCollapsed);
    }
}

void TaskBar::updateLocation() {
    fNeedRelayout = false;

    if (fIsHidden && !fIsCollapsed) {
        if (getFrame() && visible())
            getFrame()->wmHide();
        xapp->sync();
    }

    int dx, dy;
    unsigned dw, dh;
    desktop->getScreenGeometry(&dx, &dy, &dw, &dh, fScreen);

    int x = dx;
    unsigned int w = 0;
    unsigned int h = 0;

    if (taskBarWidthPercentage < 100) {
        w = (dw * taskBarWidthPercentage + 50) / 100;
        if (nonempty(taskBarJustify)) {
            if (strcmp(taskBarJustify, "left") == 0)
                x = dx;
            else if (strcmp(taskBarJustify, "right") == 0)
                x = dx + (dw - w);
            else if (strcmp(taskBarJustify, "center") == 0)
                x = dx + (dw - w)/2;
        }
    }

    updateLayout(w, h);

    if (fIsCollapsed) {
        if (fCollapseButton) {
            w = fCollapseButton->width();
            h = fCollapseButton->height() + 1;
            fCollapseButton->setPosition(0, 1);
            fCollapseButton->raise();
            fCollapseButton->show();
        }
        else {
            w = h = 0;
        }

        x = rightToLeft ? dx : dx + (dw - w);
    }

    int by = taskBarAtTop ? dy : dy + dh - 1;

    fEdgeTrigger->setGeometry(YRect(x, by, w, 1U));

    int y = taskBarAtTop ? dy : dy + dh - h;

    if ( !fIsHidden || fIsCollapsed) {
        if (getFrame()) {
            if (geometry() != YRect(x, y, w, h)) {
                XConfigureRequestEvent conf = {};
                conf.type = ConfigureRequest;
                conf.window = handle();
                conf.x = x;
                conf.y = y;
                conf.width = int(w);
                conf.height = int(h);
                conf.value_mask = CWX | CWY | CWWidth | CWHeight;
                getFrame()->configureClient(conf);
            }
            getFrame()->wmShow();
        } else
            setGeometry(YRect(x, y, w, h));
    }
    fEdgeTrigger->show((fFullscreen | fIsHidden) && !fIsCollapsed);

    if (getFrame() == nullptr) {
        showBar();
    }

    ///!!! fix
    updateWMHints();
}

void TaskBar::updateWMHints() {
    YStrut strut;
    if (!taskBarAutoHide && !fIsCollapsed) {
        YRect geo = desktop->getScreenGeometry(fScreen);
        if (y() + height() == geo.y() + geo.height()) {
            strut.bottom = Atom(height());
            strut.bottom_start_x = Atom(geo.x());
            strut.bottom_end_x = Atom(geo.x() + geo.width() - 1);
        }
        else if (y() == geo.y()) {
            strut.top = Atom(height());
            strut.top_start_x = Atom(geo.x());
            strut.top_end_x = Atom(geo.x() + geo.width() - 1);
        }
    }
    if (fStrut != strut) {
        fStrut = strut;
        MSG(("SET NET WM STRUT"));
        if (*strut) {
            setProperty(_XA_NET_WM_STRUT, XA_CARDINAL, &strut, 4);
            Atom partial[12] = {
                strut.left, strut.right, strut.top, strut.bottom,
                0, 0, 0, 0,
                strut.top_start_x, strut.top_end_x,
                strut.bottom_start_x, strut.bottom_end_x,
            };
            setProperty(_XA_NET_WM_STRUT_PARTIAL, XA_CARDINAL, partial, 12);
        } else {
            deleteProperty(_XA_NET_WM_STRUT);
            deleteProperty(_XA_NET_WM_STRUT_PARTIAL);
        }
    }
}

void TaskBar::updateWinLayer() {
    int layer = (taskBarAutoHide || fFullscreen) ? WinLayerAboveAll
              : fIsCollapsed ? WinLayerAboveDock
              : taskBarKeepBelow ? WinLayerBelow : WinLayerDock;
    if (getFrame()) {
        getFrame()->wmSetLayer(layer);
    } else {
        setLayerHint(layer);
        if (layer == WinLayerDock && limitByDockLayer)
            setWinHintsHint(winHints() | WinHintsDoNotCover);
    }
}

void TaskBar::handleFocus(const XFocusChangeEvent& focus) {
    if (focus.type == FocusOut) {
        if (focus.mode == NotifyUngrab) {
            if (focus.detail == NotifyPointer) {
                updateWMHints();
            }
        }
    }
}

void TaskBar::handleCrossing(const XCrossingEvent &crossing) {
    unsigned long last = YWindow::getLastEnterNotifySerial();
    bool ahwm_hack = (crossing.serial != last &&
        (crossing.serial != last + 1 || crossing.detail != NotifyVirtual));

    if (crossing.type == EnterNotify) {
        fEdgeTrigger->stopTimer();
    }
    else if (crossing.type == LeaveNotify) {
        if (crossing.detail == NotifyInferior ||
           (crossing.detail == NotifyVirtual && crossing.mode == NotifyGrab) ||
           (crossing.detail == NotifyAncestor && crossing.mode != NotifyNormal))
        {
            if (ahwm_hack) {
                fEdgeTrigger->stopTimer();
            }
        } else {
            if (ahwm_hack) {
                fEdgeTrigger->startTimer();
                if (manager->getFocus() == getFrame()) {
                    manager->focusLastWindow();
                }
            }
        }
    }
}

void TaskBar::paint(Graphics &g, const YRect& r) {
    if (taskbackPixbuf != null &&
        (fGradient == null ||
         fGradient->width() != width() ||
         fGradient->height() != height()))
    {
        if (taskBarDoubleHeight == false) {
            fGradient = taskbackPixbuf->scale(width(), height());
        } else {
            ref<YImage> s = taskbackPixbuf->scale(width(), (height() + 1) / 2);
            ref<YPixmap> p = YPixmap::create(width(), height(), depth());
            Graphics g(p);
            g.clear();
            g.copyImage(s, 0, 0);
            g.copyImage(s, 0, height() - s->height());
            fGradient = YImage::createFromPixmap(p);
        }
    }

    g.setColor(taskBarBg);
    //g.draw3DRect(0, 0, width() - 1, height() - 1, true);

    // When TaskBarDoubleHeight=1 this draws the upper half.
    if (fGradient != null) {
        g.drawImage(fGradient, r.x(), r.y(), r.width(), r.height(),
                    r.x(), r.y());
    }
    else if (taskbackPixmap != null) {
        g.fillPixmap(taskbackPixmap, r.x(), r.y(), r.width(), r.height(),
                     r.x(), r.y());
    }
    else if (taskBarAtTop) {
        bool dh = (r.y() + r.height() == height());
        g.fillRect(r.x(), r.y(), r.width(), r.height() - dh);
        if (dh) {
            g.setColor(taskBarBg->darker());
            g.drawLine(r.x(), height() - 1, r.x() + r.width(), height() - 1);
        }
    }
    else {
        bool dy = (r.y() == 0);
        g.fillRect(r.x(), r.y() + dy, r.width(), r.height() - dy);
        if (dy) {
            g.setColor(taskBarBg->brighter());
            g.drawLine(r.x(), 0, r.x() + r.width(), 0);
        }
    }
}

bool TaskBar::handleKey(const XKeyEvent &key) {
    return YWindow::handleKey(key);
}

void TaskBar::handleButton(const XButtonEvent &button) {
    if ((button.type == ButtonRelease) &&
        (button.button == 1 || button.button == 3) &&
        xapp->isButton(button.state, Button1Mask + Button3Mask))
    {
        windowList->showFocused(button.x_root, button.y_root);
    }
    else {
        if (button.type == ButtonPress) {
            manager->updateWorkArea();
            if (button.button == 1) {
                if (button.state & xapp->AltMask)
                    lower();
                else if (!(button.state & ControlMask))
                    raise();
            }
        }
    }
    YWindow::handleButton(button);
}

void TaskBar::contextMenu(int x_root, int y_root) {
    if (taskBarMenu->popup(this, nullptr, this, x_root, y_root,
                           YPopupWindow::pfCanFlipVertical |
                           YPopupWindow::pfCanFlipHorizontal)) {
        fMenuShown = true;
    }
}

void TaskBar::handleClick(const XButtonEvent &up, int count) {
    if (up.button == 1) {
    } else if (up.button == 2) {
        windowList->showFocused(up.x_root, up.y_root);
    } else {
        if (up.button == 3 && count == 1 && xapp->isButton(up.state, Button3Mask)) {
            contextMenu(up.x_root, up.y_root);
        }
    }
}

void TaskBar::handleEndDrag(const XButtonEvent &/*down*/, const XButtonEvent &/*up*/) {
    xapp->releaseEvents();
}
void TaskBar::handleDrag(const XButtonEvent &/*down*/, const XMotionEvent &motion) {
    bool newPosition = false;

    xapp->grabEvents(this, YWMApp::movePointer,
                         ButtonPressMask |
                         ButtonReleaseMask |
                         PointerMotionMask);


    if (motion.y_root < int(desktop->height() / 2))
        newPosition = true;

    if (taskBarAtTop != newPosition) {
        taskBarAtTop = newPosition;
        updateLocation();
    }
}

void TaskBar::popupStartMenu() {
    if (fApplications) {
        popOut();
        fApplications->popupMenu();
    }
}

void TaskBar::popupWindowListMenu() {
    if (fWinList) {
        popOut();
        fWinList->popupMenu();
    }
}

bool TaskBar::autoTimer(bool doShow) {
    MSG(("taskbar timer show=%s full=%s hidden=%s",
        boolstr(doShow), boolstr(fFullscreen), boolstr(fIsHidden)));
    updateFullscreen();
    if (fFullscreen && doShow && taskBarFullscreenAutoShow) {
        fIsHidden = false;
        obtainFocus();
    }
    if (taskBarAutoHide) {
        fIsHidden = !doShow && !hasPopup() && manager->getFocus() != getFrame();
        if (taskBarDoubleHeight == false && taskBarShowWindows) {
            fIsHidden &= !(addressBar() && addressBar()->visible());
        }
        updateLocation();
    }
    return fIsHidden == doShow && taskBarAutoHide && !fIsCollapsed;
}

void TaskBar::popOut() {
    if (fIsCollapsed) {
        handleCollapseButton();
    }
    if (taskBarAutoHide) {
        bool hidden = fIsHidden;
        fIsHidden = false;
        updateLocation();
        fIsHidden = hidden;
        if (fEdgeTrigger) {
            MSG(("start hide 4"));
            fEdgeTrigger->startTimer();
        }
    }
    relayoutNow();
}

void TaskBar::showBar() {
    if (getFrame() == nullptr) {
        manager->manageClient(this);
        if (getFrame()) {
            getFrame()->setAllWorkspaces();
            if (enableAddressBar && ::showAddressBar && taskBarDoubleHeight)
                obtainFocus();
            parent()->setTitle("TaskBarFrame");
            getFrame()->updateLayer();
        }
    }
}

void TaskBar::handleClientMessage(const XClientMessageEvent& message) {
    if (message == _XA_WM_CHANGE_STATE) {
        const long state = message.data.l[0];
        if (fIsCollapsed ? (state == NormalState) :
            (state == IconicState || state == WithdrawnState))
            handleCollapseButton();
    }
    else YFrameClient::handleClientMessage(message);
}

void TaskBar::actionPerformed(YAction action, unsigned int modifiers) {
    // The show desktop button only concerns the monitor of its own bar.
    if (action == actionShowDesktop)
        manager->toggleDesktop(fScreen);
    else
        wmActionListener->actionPerformed(action, modifiers);
}

void TaskBar::handleCollapseButton() {
    fIsCollapsed = !fIsCollapsed;
    if (fCollapseButton) {
        fCollapseButton->hide();
        ref<YImage> image = (leftToRight == fIsCollapsed)
                          ? taskbarExpandImage : taskbarCollapseImage;
        const char* text = (leftToRight == fIsCollapsed) ? "<" : ">";
        const char* ttip = fIsCollapsed ? _("Show Taskbar") : _("Hide Taskbar");
        if (image != null) {
            fCollapseButton->setImage(image);
        } else {
            fCollapseButton->setText(text);
        }
        fCollapseButton->setToolTip(ttip);
        fCollapseButton->realize();
    }

    if (fIsCollapsed)
        updateWinLayer();
    relayout();
    updateLocation();
    if (fIsCollapsed == false)
        updateWinLayer();
    setFrameState(fIsCollapsed ? IconicState : NormalState);
    xapp->sync();
}

void TaskBar::handlePopDown(YPopupWindow* popup) {
    if (taskBarMenu._ptr() == popup) {
        taskBarMenu = null;
        fMenuShown = false;
    }
}

void TaskBar::configure(const YRect2& r) {
    if (r.resized() && 1 < r.width() && !fIsCollapsed) {
        repaint();
        clearWindow();
    }
    updateWMHints();
}

void TaskBar::repaint() {
    GraphicsBuffer(this).paint();
}

void TaskBar::detachDesktopTray() {
    if (fDesktopTray) {
        MSG(("detach Tray"));
        fDesktopTray->detachTray();
        delete fDesktopTray; fDesktopTray = nullptr;
    }
}

void TaskBar::updateFrame(YFrameWindow* frame) {
    if (find(fUpdates, frame) < 0)
        fUpdates += frame;
}

void TaskBar::delistFrame(YFrameWindow* frame, TaskBarApp* task, TrayApp* tray) {
    findRemove(fUpdates, frame);
    if (taskPane() && task)
        taskPane()->remove(task);
    if (windowTrayPane() && tray)
        windowTrayPane()->remove(tray);
}

TaskBarApp *TaskBar::addTasksApp(YFrameWindow* frame) {
    return taskPane() ? taskPane()->addApp(frame) : nullptr;
}

void TaskBar::relayoutTasks() {
    if (taskPane())
        taskPane()->relayout();
}

TrayApp *TaskBar::addTrayApp(YFrameWindow* frame) {
    return windowTrayPane() ? windowTrayPane()->addApp(frame) : nullptr;
}

void TaskBar::relayoutTray() {
    if (windowTrayPane())
        windowTrayPane()->relayout();
}

void TaskBar::showAddressBar() {
    popOut();
    if (fAddressBar) {
        obtainFocus();
        fAddressBar->showNow();
    }
}

void TaskBar::obtainFocus() {
    getFrame()->focus();
    manager->switchFocusTo(getFrame(), true);
}

void TaskBar::setWorkspaceActive(int workspace, bool active) {
    if (taskBarShowWorkspaces && fWorkspaces) {
        YDimension dim(fWorkspaces->dimension());
        fWorkspaces->setPressed(workspace, active);
        if (dim != fWorkspaces->dimension()) {
            relayout();
        }
    }
}

void TaskBar::workspacesRepaint(int workspace) {
    if (taskBarShowWorkspaces && fWorkspaces) {
        fWorkspacesUpdate = true;
        fWorkspaces->repaintWorkspace(workspace);
    }
}

void TaskBar::workspacesUpdateButtons() {
    fButtonUpdate = true;
}

void TaskBar::buttonUpdate() {
    if (taskBarShowWorkspaces && fWorkspaces) {
        YDimension dim(fWorkspaces->dimension());
        fWorkspaces->updateButtons();
        if (dim != fWorkspaces->dimension()) {
            relayout();
        }
    }
}

void TaskBar::workspacesRelabelButtons() {
    if (taskBarShowWorkspaces && fWorkspaces) {
        YDimension dim(fWorkspaces->dimension());
        fWorkspaces->relabelButtons();
        if (dim != fWorkspaces->dimension()) {
            relayout();
        }
    }
}

void TaskBar::keyboardUpdate(mstring keyboard) {
    if (fKeyboardStatus) {
        fKeyboardStatus->updateKeyboard(keyboard);
    }
}

bool TaskBar::windowTrayRequestDock(Window w) {
    if (fDesktopTray) {
        fDesktopTray->trayRequestDock(w, "SystemTray");
        return true;
    }
    return false;
}

// The bar that lists a window: the bar of the monitor the window is on, or
// the primary bar when that monitor has none (as with a single bar).
TaskBar* TaskBar::barOfWindow(ClientData* data) {
    YFrameWindow* frame = dynamic_cast<YFrameWindow*>(data);
    TaskBar* bar = frame ? onScreen(frame->getScreen()) : nullptr;
    return bar ? bar : taskBar;
}

static YRect monitorOf(const TaskBar* bar) {
    return desktop->getScreenGeometry(bar->screen());
}

// The bars in the order of their monitors on the desktop: row by row from
// the top, each row from left to right. A row begins with the topmost
// monitor not placed yet, then leftmost, and takes every monitor that
// starts above its bottom edge. A monitor below, even one that touches
// the edges of two above it, comes after all monitors of the row above.
static void barsByPosition(YArray<TaskBar*>& bars) {
    YArray<TaskBar*> rest;
    for (int i = 0; i < taskBars.getCount(); ++i)
        rest.append(taskBars[i]);

    while (rest.nonempty()) {
        int top = 0;
        for (int i = 1; i < rest.getCount(); ++i) {
            const YRect a(monitorOf(rest[i])), b(monitorOf(rest[top]));
            if (a.y() < b.y() || (a.y() == b.y() && a.x() < b.x()))
                top = i;
        }
        const YRect first(monitorOf(rest[top]));
        const int bottom = first.y() + int(first.height());
        const int start = bars.getCount();

        for (int i = 0; i < rest.getCount(); ) {
            const YRect r(monitorOf(rest[i]));
            if (r.y() >= bottom) {
                ++i;
                continue;
            }
            int at = bars.getCount();
            while (at > start) {
                const YRect o(monitorOf(bars[at - 1]));
                if (o.x() < r.x() || (o.x() == r.x() && o.y() <= r.y()))
                    break;
                --at;
            }
            bars.insert(at, rest[i]);
            rest.remove(i);
        }
    }
}

// The windows of all bars in switching order, each one once.
void TaskBar::collectWindowCycle(YArray<TaskBarApp*>& cycle) {
    YArray<TaskBar*> bars;
    barsByPosition(bars);
    for (int i = 0; i < bars.getCount(); ++i) {
        if (bars[i]->taskPane() == nullptr)
            continue;
        YArray<TaskBarApp*> apps;
        bars[i]->taskPane()->collectShown(apps);
        for (int k = 0; k < apps.getCount(); ++k)
            if (barOfWindow(apps[k]->getFrame()) == bars[i])
                cycle.append(apps[k]);
    }
}

void TaskBar::switchWindow(int step) {
    ClientData* focused = manager->getFocused();
    YArray<TaskBarApp*> cycle;
    collectWindowCycle(cycle);
    const int count = cycle.getCount();
    for (int i = 0; i < count; ++i) {
        if (cycle[i]->getFrame() == focused) {
            TaskBarApp* app = cycle[(i + step + count) % count];
            if (app != cycle[i])
                app->activate();
            break;
        }
    }
}

void TaskBar::switchToPrev() {
    switchWindow(-1);
}

void TaskBar::switchToNext() {
    switchWindow(+1);
}

// Shift the button of the focused window on the bar of its monitor. At the
// end of that bar the window moves on to the monitor of the next bar that
// way, and its button to the near end of that bar: the bars act as one
// long row, which wraps around at its first and last button.
void TaskBar::moveWindowButton(int step) {
    YFrameWindow* frame = dynamic_cast<YFrameWindow*>(manager->getFocused());
    TaskBar* bar = frame ? barOfWindow(frame) : nullptr;
    TaskPane* pane = bar ? bar->taskPane() : nullptr;
    if (pane == nullptr || pane->getActiveButton() == nullptr ||
        pane->moveButton(step))
        return;

    YArray<TaskBar*> bars;
    barsByPosition(bars);
    const int count = bars.getCount();
    const int index = find(bars, bar);
    if (count > 1 && index >= 0) {
        TaskBar* target = bars[(index + step + count) % count];
        if (target->taskPane()) {
            frame->moveToScreen(target->screen());
            // Do not wait for the deferred update: the button is needed now.
            frame->updateAppStatus();
            target->taskPane()->moveToEnd(frame, step < 0);
        }
    }
}

void TaskBar::movePrev() {
    moveWindowButton(-1);
}

void TaskBar::moveNext() {
    moveWindowButton(+1);
}

void TaskBar::refresh() {
    if (fApplications)
        fApplications->repaint();
    if (fWinList)
        fWinList->repaint();
    if (fShowDesktop)
        fShowDesktop->repaint();
    if (fObjectBar)
        fObjectBar->refresh();
}

// vim: set sw=4 ts=4 et:
