/*
 * PmdSettingsWindow -- see SettingsWindow.h.
 *
 * Three kinds of option, by when they take effect (as in the GNOME app's
 * Preferences):
 *
 *   at once    how the picture is drawn (aspect, scaling), the colors and the
 *              monitor, the sound on/off and its levels, the key mode, the
 *              tape options, the gamepads;
 *   machine    model, ROM module, peripherals, the keyboard options -- the
 *              machine is rebuilt or cold-started at once (FujiNet stays up,
 *              the link reconnects);
 *   session    the FujiNet choices decide what the session starts, so they
 *              apply when the window closes, by restarting it.
 *
 * Copyright (C) 2026 Thomas Cherryhomes, FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#import "SettingsWindow.h"

#import "DisplayView.h"

#include <math.h>
#include <string.h>

FUJI_SETTINGS_STORE(store, pmd85session);
FUJI_SETTINGS_PADS(pads, pmd85session);

static NSString *str(const char *s)
{
    return s ? ([NSString stringWithUTF8String:s] ?: @"") : @"";
}

NSString *const PmdInfoIcon = @"PmdInfoIcon";

static BOOL is(NSString *key, const char *name)
{
    return !strcmp(key.UTF8String, name);
}

@implementation PmdSettingsWindow {
    pmd85session *_session;

    NSPopUpButton *_model, *_module, *_signal, *_monitor;
    NSTextField *_moduleFile;
    NSSlider *_beeperLevel, *_mif85Level;
    NSTextField *_beeperText, *_mif85Text;
    NSMutableArray<NSButton *> *_boxes;     /* every checkbox, to follow the menus */
}

+ (NSArray<NSString *> *)paneNames
{
    return @[ @"Machine", @"Video", @"Audio", @"Input", @"FujiNet" ];
}

- (instancetype)initWithSession:(pmd85session *)session
{
    self = [super initWithSession:session store:&store pads:&pads];
    if (!self) return nil;
    _session = session;
    _boxes = [NSMutableArray array];
    return self;
}

/* No help pages in this app yet: a button that takes no room. */
- (NSButton *)helpButton
{
    NSButton *none = [[NSButton alloc] initWithFrame:NSZeroRect];
    none.hidden = YES;
    [none.widthAnchor constraintEqualToConstant:0].active = YES;
    [none.heightAnchor constraintEqualToConstant:0].active = YES;
    return none;
}

- (void)resetBindings { pmd85session_bindings_reset(_session); }

/* Headings at the pane's left edge, as the GNOME app's: the panes are long. */
- (FujiSettingsForm *)form
{
    FujiSettingsForm *form = [super form];
    form.wide = YES;
    return form;
}

/* The short hint under a control, and an ⓘ whose tooltip has the whole of
 * it. Note-styled as the form's own notes, as wide as their column less the
 * icon (FIELD_W in settings/SettingsForm.m). */
#define INFO_NOTE_W 380.0

- (NSGridRow *)addNote:(NSString *)text info:(NSString *)info into:(FujiSettingsForm *)form
{
    NSTextField *note = [NSTextField wrappingLabelWithString:text];
    note.font = [NSFont systemFontOfSize:NSFont.smallSystemFontSize];
    note.textColor = NSColor.secondaryLabelColor;
    note.selectable = NO;
    /* as wide as its text, the icon right after it -- with room for the text
     * container's own padding, or the label measures as two lines and its
     * last word may be cut (settings_test said so) */
    const CGFloat width = MIN(ceil(note.attributedStringValue.size.width) + 8.0, INFO_NOTE_W);
    note.preferredMaxLayoutWidth = width;
    [note.widthAnchor constraintEqualToConstant:width].active = YES;
    NSImageView *icon = [NSImageView imageViewWithImage:
        [NSImage imageWithSystemSymbolName:@"info.circle" accessibilityDescription:@"More"]];
    icon.identifier = PmdInfoIcon;
    icon.contentTintColor = NSColor.secondaryLabelColor;
    icon.toolTip = info;
    NSStackView *both = [NSStackView stackViewWithViews:@[ note, icon ]];
    both.spacing = 4;
    both.alignment = NSLayoutAttributeTop;
    NSGridRow *row = [form addLabel:nil control:both];
    row.rowAlignment = NSGridRowAlignmentNone;       /* a stack has no baseline */
    if (row.topPadding == 10.0) row.topPadding = 5.0;   /* a note's gap, not a control's */
    return row;
}

- (NSButton *)box:(NSString *)title key:(NSString *)key fallback:(int)def
{
    NSButton *box = [super box:title key:key fallback:def];
    [_boxes addObject:box];
    return box;
}

/* Every checkbox and pop-up of the store ends here. */
- (void)set:(NSString *)key value:(int)value
{
    const char *k = key.UTF8String;
    if (is(key, "ram256k") || is(key, "compat_mode") || is(key, "mouse602")) {
        pmd85session_set_peripheral(_session, k, value);
    } else if (is(key, "pmd32") || is(key, "joystick")) {
        /* they decide which joysticks there are */
        pmd85session_set_peripheral(_session, k, value);
        [self refreshPads];
        if (self.onInput) self.onInput();
    } else if (is(key, "mif85")) {
        pmd85session_set_peripheral(_session, k, value);
        _mif85Level.enabled = value != 0;
    } else if (is(key, "exchange_zy") || is(key, "numpad")) {
        pmd85session_set_int(_session, k, value);
        pmd85session_hard_reset(_session);
    } else if (is(key, "tape_flash") || is(key, "tape_sound")) {
        int flash = pmd85session_get_int(_session, "tape_flash", 1);
        int sound = pmd85session_get_int(_session, "tape_sound", 0);
        if (is(key, "tape_flash")) flash = value;
        else sound = value;
        pmd85session_set_tape_options(_session, flash, sound);
    } else if (is(key, "enable_audio")) {
        if (pmd85session_set_audio_enabled(_session, value) != 0)
            NSLog(@"sound: %s", pmd85session_last_error(_session));
    } else if (is(key, "key_mode")) {
        pmd85session_set_key_mode(_session, value);
    } else if (is(key, "aspect_mode") || is(key, "scaling")) {
        pmd85session_set_int(_session, k, value);
        if (self.onDisplay) self.onDisplay();
    } else if (is(key, "analog_stick") || is(key, "mouse_hide_pointer")) {
        pmd85session_set_int(_session, k, value);     /* read where it is used */
    } else {
        [super set:key value:value];                  /* the FujiNet's: on close */
    }
}

/* ---- Machine ------------------------------------------------------------- */

- (NSView *)machinePane
{
    pmd85session *s = _session;
    FujiSettingsForm *form = [self form];
    [form addHeading:@"Machine"];
    [form addNote:@"Changing these restarts the PMD (FujiNet keeps running)."];
    _model = FujiSettingsPopUp(FujiSettingsNames(pmd85session_model_name), pmd85session_model(s),
                               self, @selector(modelChanged:));
    [form addLabel:@"Model" control:_model];
    _module = FujiSettingsPopUp(FujiSettingsNames(pmd85session_module_name), pmd85session_module(s),
                                self, @selector(moduleChanged:));
    [form addLabel:@"ROM module" control:_module];
    [form addNote:@"FujiNet boots FujiNet CONFIG on a PMD 85-2 or 85-2A; other models start "
                  @"it from the monitor."];
    _moduleFile = [form addFile:@"Module file" buttons:@[
        [NSButton buttonWithTitle:@"Choose\u2026" target:self action:@selector(chooseModuleFile:)],
    ]];
    [form addNote:@"Your own .rmm (a 32 KB ROM pack) or .mrm (MegaModule) image."];
    [form beginGroup];
    [form addLabel:nil control:[self box:@"256 KB RAM expansion (PMD 85-2A and 85-3)"
                                     key:@"ram256k" fallback:0]];
    [form addLabel:nil control:[self box:@"PMD 85-2 compatibility (PMD 85-3)"
                                     key:@"compat_mode" fallback:0]];
    [form addNote:@"The 85-3 starts in the 85-2 mode, which auto-runs the ROM module."];

    [form addHeading:@"Peripherals"];
    [form addLabel:nil control:[self box:@"PMD 32 disk drive" key:@"pmd32" fallback:0]];
    [form addNote:@"On the GPIO port (takes joystick port A); the PMD restarts. Its disks are "
                  @"in Machine \u25B8 PMD 32 Disks."];
    [form addLabel:nil control:[self box:@"Tape flash load" key:@"tape_flash" fallback:1]];
    [form addNote:@"A program's body goes into memory at once; off loads in real time at 1200 Bd."];
    [form addLabel:nil control:[self box:@"Tape sound" key:@"tape_sound" fallback:0]];
    [form addNote:@"The tape's signal on the speaker while it plays. Both apply at once."];
    [self refreshModule];
    return form;
}

- (void)modelChanged:(NSPopUpButton *)p
{
    if ((int)p.indexOfSelectedItem != pmd85session_model(_session))
        pmd85session_set_model(_session, (int)p.indexOfSelectedItem);
}

- (void)refreshModule
{
    if (!_module) return;
    const char *path = pmd85session_module_file(_session);
    [_module selectItemAtIndex:pmd85session_module(_session)];
    _moduleFile.stringValue = !(path && *path) ? @"None chosen"
                            : pmd85session_module_file_ok(_session) ? str(path).lastPathComponent
                            : @"Missing: choose it again";
    _moduleFile.toolTip = path && *path ? str(path) : nil;
}

- (void)chooseModuleFile:(id)sender
{
    (void)sender;
    __weak PmdSettingsWindow *weakSelf = self;
    if (self.onChooseModule)
        self.onChooseModule(self.window, ^(BOOL chosen) {
            (void)chosen;
            [weakSelf refreshModule];
        });
    else
        [self refreshModule];
}

- (void)moduleChanged:(NSPopUpButton *)p
{
    const int m = (int)p.indexOfSelectedItem;
    if (m == pmd85session_module(_session)) return;
    if (m == PMD85SESSION_MODULE_FILE && !pmd85session_module_file_ok(_session)) {
        [self chooseModuleFile:nil];      /* switches, or puts the pop-up back */
        return;
    }
    pmd85session_set_module(_session, m);
    [self refreshModule];
}

/* ---- Video --------------------------------------------------------------- */

- (NSView *)videoPane
{
    pmd85session *s = _session;
    FujiSettingsForm *form = [self form];
    [form addHeading:@"Picture"];
    _signal = FujiSettingsPopUp(FujiSettingsNames(pmd85session_signal_name),
                                pmd85session_video_signal(s), self, @selector(signalChanged:));
    [form addLabel:@"Colors" control:_signal];
    [self addNote:@"The computer's output: black-and-white, RGBM or ColorACE (Cmd+Shift+C)."
             info:@"What the computer puts out: the stock black-and-white picture (full and half "
                  @"bright, blinking), or the RGBM or ColorACE color modification. Cmd+Shift+C "
                  @"steps through them." into:form];
    _monitor = FujiSettingsPopUp(FujiSettingsNames(pmd85session_monitor_name),
                                 pmd85session_monitor(s), self, @selector(monitorChanged:));
    [form addLabel:@"Monitor" control:_monitor];
    [form addNote:@"What it is shown on: a black-and-white or green monitor shows colors as "
                  @"brightness."];
    [form beginGroup];
    [form addLabel:@"Aspect ratio" control:[self popUp:@[ @"TV (4:3)", @"Square pixels", @"Integer scale" ]
                                                  key:@"aspect_mode" fallback:PMD85SESSION_ASPECT_TV]];
    [form addLabel:@"Scaling" control:[self popUp:@[ @"Sharp", @"Nearest", @"Smooth" ]
                                             key:@"scaling" fallback:PMD_SCALING_SHARP]];
    [self addNote:@"Sharp: even, crisp pixels at any size."
             info:@"Sharp: even, crisp pixels at any size. Nearest: crisp, uneven. Smooth: soft. "
                  @"(Integer scale is always crisp.)" into:form];
    [form addNote:@"These apply at once."];
    return form;
}

- (void)signalChanged:(NSPopUpButton *)p
{
    pmd85session_set_video_signal(_session, (int)p.indexOfSelectedItem);
}

- (void)monitorChanged:(NSPopUpButton *)p
{
    pmd85session_set_monitor(_session, (int)p.indexOfSelectedItem);
}

/* ---- Audio --------------------------------------------------------------- */

/* A level, 0 to 200 %, its value beside it; 100 (the beeper and the MIF 85
 * about as loud) is the middle tick. */
- (void)addLevel:(NSString *)label value:(int)value slider:(NSSlider * __strong *)slider
            text:(NSTextField * __strong *)text into:(FujiSettingsForm *)form
{
    NSSlider *sl = FujiSettingsSlider(value, self, @selector(levelChanged:));
    sl.maxValue = PMD85SESSION_LEVEL_MAX;
    sl.doubleValue = value;               /* the slider took it as at most 100 */
    sl.numberOfTickMarks = 5;
    sl.continuous = YES;
    NSTextField *t = [NSTextField labelWithString:[NSString stringWithFormat:@"%d %%", value]];
    [t.widthAnchor constraintEqualToConstant:48].active = YES;
    NSStackView *row = [NSStackView stackViewWithViews:@[ sl, t ]];
    row.spacing = 8;
    NSGridRow *r = [form addLabel:label control:row];
    r.rowAlignment = NSGridRowAlignmentNone;     /* a slider has no baseline */
    r.yPlacement = NSGridCellPlacementCenter;
    *slider = sl;
    *text = t;
}

- (NSView *)audioPane
{
    pmd85session *s = _session;
    FujiSettingsForm *form = [self form];
    [form addHeading:@"Sound"];
    [form addLabel:nil control:[self box:@"Sound" key:@"enable_audio" fallback:1]];
    [form addNote:@"All of the PMD's sound, and FujiNet's. The levels are balanced: at 100 % the "
                  @"beeper and the MIF 85 sound about as loud."];
    [self addLevel:@"Beeper" value:pmd85session_beeper_level(s) slider:&_beeperLevel
              text:&_beeperText into:form];
    [form addNote:@"The speaker, and the tape."];
    [form addHeading:@"MIF 85"];
    [form addLabel:nil control:[self box:@"MIF 85 music interface" key:@"mif85" fallback:0]];
    [form addNote:@"SAA1099 sound on ports ECh-EFh (the PMD restarts)."];
    [self addLevel:@"MIF 85" value:pmd85session_mif85_level(s) slider:&_mif85Level
              text:&_mif85Text into:form];
    [form addNote:@"The sound and the levels apply at once."];
    return form;
}

- (void)levelChanged:(NSSlider *)sender
{
    (void)sender;
    const int beeper = (int)lround(_beeperLevel.doubleValue);
    const int mif = (int)lround(_mif85Level.doubleValue);
    _beeperText.stringValue = [NSString stringWithFormat:@"%d %%", beeper];
    _mif85Text.stringValue = [NSString stringWithFormat:@"%d %%", mif];
    pmd85session_set_audio_levels(_session, beeper, mif);
}

/* ---- Input --------------------------------------------------------------- */

- (NSView *)inputPane
{
    FujiSettingsForm *form = [self form];
    [form addHeading:@"Keyboard"];
    [self addNote:@"F1\u2013F12 are K0\u2013K11; Esc and Control are STOP."
             info:@"F1\u2013F12 are K0\u2013K11 (FujiNet CONFIG starts with K10 = F11: if the Mac "
                  @"takes F11 to show the desktop, turn that off in System Settings \u25B8 Keyboard "
                  @"\u25B8 Keyboard Shortcuts, or press Fn+F11). Esc and Control are STOP, Tab is "
                  @"C-D, ` is WRK, Page Up/Down are RCL/CLR. The app's keys are Command ones: "
                  @"Cmd+R RESET, Cmd+Shift+R cold restart, Cmd+Shift+C colors, Cmd+T the tape, "
                  @"Cmd+P play/stop, Cmd+V paste, Option+F9 or Cmd+J the Controllers window, "
                  @"Option+F12 or Cmd+D the debugger." into:form];
    [form addLabel:@"Keys" control:[self popUp:@[ @"Positional", @"Natural" ] key:@"key_mode"
                                      fallback:PMD85SESSION_KEYS_POSITIONAL]];
    [self addNote:@"Positional: keys by their place. Natural: by the character they type."
             info:@"Positional: each key is the PMD key in its place, on any layout. Natural: a key "
                  @"types the character it types on the Mac (the PMD's Shift as that needs); keys "
                  @"with no character go by place. Edit \u25B8 Paste (Cmd+V) types the clipboard; "
                  @"any key stops it." into:form];
    [form addLabel:nil control:[self box:@"Swap Z and Y" key:@"exchange_zy" fallback:1]];
    [form addNote:@"Positional keys: on for a QWERTY keyboard, off for QWERTZ."];
    [form addLabel:nil control:[self box:@"Numeric keypad types digits and operators"
                                     key:@"numpad" fallback:1]];
    [form addNote:@"These two restart the PMD."];

    [form addHeading:@"Gamepads"];
    [form addLabel:nil control:[self box:@"Joystick 4004/482" key:@"joystick" fallback:1]];
    [form addNote:@"The interface on the GPIO ports (the PMD restarts)."];
    [self addPads:@[ @"Automatic", @"Joystick 1", @"Joystick 2" ] label:@"Drives" into:form];
    [self addNote:@"The D-pad steers; A, B, the shoulders and the triggers fire."
             info:@"Each gamepad drives a joystick: the D-pad steers; A, B, the shoulders and the "
                  @"triggers fire. Joystick 1 is GPIO port A (not while the PMD 32 is connected), "
                  @"joystick 2 port B. A gamepad plugged in takes the first free joystick; Drives "
                  @"puts it on one for good." into:form];
    [form addLabel:nil control:[self box:@"Left stick steers" key:@"analog_stick" fallback:1]];
    [form addNote:@"The analog stick works as the joystick too, besides the D-pad."];
    [form beginGroup];
    [self addControlsInto:form];

    [form addHeading:@"Mouse 602"];
    [form addLabel:nil control:[self box:@"Mouse 602 on port 8Ch" key:@"mouse602" fallback:0]];
    [self addNote:@"The pointer over the PMD's screen moves the mouse."
             info:@"The pointer over the PMD's screen moves the mouse and its buttons are the "
                  @"mouse's (the middle one presses both). PMD 85-1, -2, -2A, -3 and Consul 2717; "
                  @"the PMD restarts." into:form];
    [form addLabel:nil control:[self box:@"Hide the pointer over the screen"
                                     key:@"mouse_hide_pointer" fallback:1]];
    [form addNote:@"PMD software draws its own."];
    return form;
}

/* ---- FujiNet ------------------------------------------------------------- */

- (NSView *)fujiNetPane
{
    FujiSettingsForm *form = [self form];
    [form addHeading:@"FujiNet"];
    [form addLabel:nil control:[self box:@"Built-in FujiNet" key:@"enable_fujinet" fallback:1]];
    [form addNote:[NSString stringWithFormat:@"The PMD talks DriveWire to FujiNet through a Becker "
                      @"port, now %@.", str(pmd85session_becker_endpoint(_session))]];
    [form beginGroup];
    [self addExternal:@"127.0.0.1:11532" into:form];
    [form addNote:@"Where the other FujiNet listens, e.g. fujinet-pc on another machine: its [BOIP] "
                  @"port."];
    [form beginGroup];
    [form addNote:@"These restart the session when this window closes."];
    [form beginGroup];
    [self addWebUIInto:form];
    [self addSdFolder:pmd85session_sd_path(_session) into:form];
    return form;
}

/* ---- the window's -------------------------------------------------------- */

- (NSView *)buildPane:(NSString *)name
{
    if ([name isEqual:[self.class paneNames].firstObject]) [_boxes removeAllObjects];
    if ([name isEqual:@"Machine"]) return [self machinePane];
    if ([name isEqual:@"Video"]) return [self videoPane];
    if ([name isEqual:@"Audio"]) return [self audioPane];
    if ([name isEqual:@"Input"]) return [self inputPane];
    return [self fujiNetPane];
}

- (void)panesBuilt
{
    [super panesBuilt];
    _mif85Level.enabled = pmd85session_get_int(_session, "mif85", 0) != 0;
}

/* What the menus may have changed meanwhile: the model, the module, the
 * colors, the peripherals. */
- (void)tick
{
    [super tick];
    if (!self.built) return;
    pmd85session *s = _session;
    [_model selectItemAtIndex:pmd85session_model(s)];
    [_signal selectItemAtIndex:pmd85session_video_signal(s)];
    [_monitor selectItemAtIndex:pmd85session_monitor(s)];
    [self refreshModule];
    for (NSButton *b in _boxes) {
        const int on = pmd85session_get_int(s, b.identifier.UTF8String, b.state == NSControlStateValueOn);
        b.state = on ? NSControlStateValueOn : NSControlStateValueOff;
    }
    _mif85Level.enabled = pmd85session_get_int(s, "mif85", 0) != 0;
}

- (void)closed
{
    pmd85session_settings_flush(_session);
    [super closed];
}
@end
