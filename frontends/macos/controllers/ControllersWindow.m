/*
 * PmdControllersWindow -- the PMD 85's controls as a player sees them: the two
 * Irisa K20 joysticks (the 4004/482's, GPIO A and B) and, below them when the
 * Keyboard check is on, the PMD 85's keyboard in its case. Both are the
 * core's pictures (pmd85controls.h): a display list in millimetres, painted
 * here with CoreGraphics and CoreText and hit-tested by the core, so the Mac
 * shows what GNOME shows (frontends/gnome/controllers/controllers_window.c,
 * which this follows step by step).
 *
 * Mouse: a press on a K20's dome tilts the stick towards the pointer (eight
 * ways) and a drag follows it; the fire button answers on the front of the
 * case round it; the right button (or a Control-click) anywhere on a K20
 * fires, and each button holds its own part, so the right one fires while
 * the left keeps the stick over. A press on a key holds it; Shift and STOP
 * latch for the next key (the core does that: a mouse holds one key at a
 * time); RST with Shift is the machine's RESET. Losing key status or hiding
 * lets go of whatever the mouse holds.
 *
 * What the machine sees -- the joysticks from every source, the keyboard
 * matrix, the LEDs -- is polled every frame and painted, so the window is a
 * gamepad and keyboard tester as well. Under each K20, the gamepad that
 * drives it (Automatic, or a pad put on it: the same assignment as
 * Settings > Gamepads).
 *
 * MAP MODE: Map arms it -- a click on a direction of a stick or on a fire
 * button picks the target, then the next key or gamepad button is bound to
 * it (the hint line names what it took that from). Escape backs out a step,
 * Clear takes the picked target's key and button away, Defaults puts every
 * binding back. Option and Command are never bound: they are the app's.
 *
 * Keys typed here go to the PMD as in the main window (KeyForward.m), and
 * Option+F9 (which hides this again) and Option+F12 do what they do there --
 * except in Map mode, where the next key is the binding. No view here takes
 * the keyboard: the panel itself is the first responder.
 *
 * FIXED SIZE, FLOATING: an NSPanel without a resize mask, sized from its
 * contents; it changes size only with the Keyboard check (the top edge stays
 * put). Hidden at start, ordered out rather than closed. Its timer runs only
 * while it can be seen.
 *
 * After fujinet-go-atari800-desktop's Controllers panel (Thomas
 * Cherryhomes): its shell, Map mode and the keys. Built and verified on CI.
 *
 * Copyright (C) 2026 Thomas Cherryhomes, FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#import "ControllersWindow.h"

#import <CoreText/CoreText.h>

#import "../AppDelegate.h"
#import "../KeyForward.h"

#include <math.h>
#include <string.h>

#define SCALE     1.7       /* points per millimetre */
#define MARGIN    12.0
#define BTN_H     28.0
#define POPUP_W   150.0
#define MAX_PADS  8

static NSString *nsstr(const char *s)
{
    return [NSString stringWithUTF8String:s ? s : ""] ?: @"";
}

static NSColor *accentFill(void)
{
    return [NSColor colorWithSRGBRed:((PMD85_ACCENT_RGB >> 16) & 0xFF) / 255.0
                               green:((PMD85_ACCENT_RGB >> 8) & 0xFF) / 255.0
                                blue:(PMD85_ACCENT_RGB & 0xFF) / 255.0
                               alpha:1.0];
}

/* Toggled-on look for a push button: the accent bezel and a white title. */
static void setButtonAccent(NSButton *button, BOOL active)
{
    NSString *title = [button.title copy];
    if (active) {
        NSMutableParagraphStyle *para = [[NSMutableParagraphStyle alloc] init];
        para.alignment = NSTextAlignmentCenter;
        button.bezelColor = accentFill();
        button.attributedTitle = [[NSAttributedString alloc]
            initWithString:title
                attributes:@{
                    NSFontAttributeName: button.font ?: [NSFont systemFontOfSize:[NSFont systemFontSize]],
                    NSForegroundColorAttributeName: NSColor.whiteColor,
                    NSParagraphStyleAttributeName: para
                }];
    } else {
        button.bezelColor = nil;
        button.title = title;       /* drops the attributed title */
    }
}

/* ---- painting the display list -------------------------------------------------- */

typedef struct {
    CGFloat fg[4];      /* PMD85_ART_THEME_FG: the theme's text colour */
} Paint;

static BOOL setFill(CGContextRef ctx, uint32_t c, const Paint *p)
{
    if (c == PMD85_ART_THEME_FG) {
        CGContextSetRGBFillColor(ctx, p->fg[0], p->fg[1], p->fg[2], p->fg[3]);
        return YES;
    }
    if (!(c >> 24)) return NO;
    CGContextSetRGBFillColor(ctx, ((c >> 16) & 0xFF) / 255.0, ((c >> 8) & 0xFF) / 255.0,
                             (c & 0xFF) / 255.0, (c >> 24) / 255.0);
    return YES;
}

static BOOL setStroke(CGContextRef ctx, uint32_t c, const Paint *p)
{
    if (c == PMD85_ART_THEME_FG) {
        CGContextSetRGBStrokeColor(ctx, p->fg[0], p->fg[1], p->fg[2], p->fg[3]);
        return YES;
    }
    if (!(c >> 24)) return NO;
    CGContextSetRGBStrokeColor(ctx, ((c >> 16) & 0xFF) / 255.0, ((c >> 8) & 0xFF) / 255.0,
                               (c & 0xFF) / 255.0, (c >> 24) / 255.0);
    return YES;
}

static void fillStroke(CGContextRef ctx, CGPathRef path, const pmd85_art *a, const Paint *p)
{
    if (setFill(ctx, a->fill, p)) {
        CGContextAddPath(ctx, path);
        CGContextFillPath(ctx);
    }
    if (a->lw > 0 && setStroke(ctx, a->stroke, p)) {
        CGContextSetLineWidth(ctx, a->lw);
        CGContextAddPath(ctx, path);
        CGContextStrokePath(ctx);
    }
}

static CGPathRef roundedPath(const pmd85_art *a)
{
    const CGRect r = CGRectMake(a->x, a->y, a->w > 0 ? a->w : 0, a->h > 0 ? a->h : 0);
    CGFloat rad = fmin(a->r, fmin(r.size.width, r.size.height) / 2.0 - 1e-4);
    if (rad < 0.01) return CGPathCreateWithRect(r, NULL);
    return CGPathCreateWithRoundedRect(r, rad, rad, NULL);
}

/* TEXT: the em is a->h millimetres; drawn in points (the CTM unscaled for
 * it), so CoreText picks the optical size the window really shows. */
static void paintText(CGContextRef ctx, const pmd85_art *a, const Paint *p)
{
    if (!a->text[0] || !setFill(ctx, a->fill, p)) return;
    const CGFloat stretch = a->w > 0 ? a->w : 1.0;
    NSFont *font = [NSFont systemFontOfSize:a->h * SCALE
                                     weight:a->bold ? NSFontWeightBold : NSFontWeightRegular];
    NSDictionary *attrs = @{
        NSFontAttributeName: font,
        (__bridge NSString *)kCTForegroundColorFromContextAttributeName: @YES,
    };
    NSAttributedString *text = [[NSAttributedString alloc] initWithString:nsstr(a->text)
                                                               attributes:attrs];
    CTLineRef line = CTLineCreateWithAttributedString((__bridge CFAttributedStringRef)text);
    const CGFloat width = CTLineGetTypographicBounds(line, NULL, NULL, NULL) / SCALE * stretch;
    const CGFloat x = a->x - (a->align == 1 ? width / 2.0 : a->align == 2 ? width : 0.0);
    CGContextSaveGState(ctx);
    CGContextTranslateCTM(ctx, x, a->y);
    CGContextScaleCTM(ctx, stretch / SCALE, 1.0 / SCALE);
    CGContextSetTextMatrix(ctx, CGAffineTransformMakeScale(1.0, -1.0));   /* a flipped view */
    CGContextSetTextPosition(ctx, 0, 0);
    CTLineDraw(line, ctx);
    CGContextRestoreGState(ctx);
    CFRelease(line);
}

static void paintArt(CGContextRef ctx, const pmd85_art *art, int n, const Paint *p)
{
    CGContextSetLineJoin(ctx, kCGLineJoinRound);
    for (int i = 0; i < n; i++) {
        const pmd85_art *a = &art[i];
        switch (a->op) {
        case PMD85_ART_RECT: {
            CGPathRef path = roundedPath(a);
            fillStroke(ctx, path, a, p);
            CGPathRelease(path);
            break;
        }
        case PMD85_ART_CIRCLE: {
            CGPathRef path = CGPathCreateWithEllipseInRect(
                CGRectMake(a->x - a->w, a->y - a->w, 2 * a->w, 2 * a->w), NULL);
            fillStroke(ctx, path, a, p);
            CGPathRelease(path);
            break;
        }
        case PMD85_ART_POLY:
        case PMD85_ART_LINE: {
            if (!a->npts) break;
            CGMutablePathRef path = CGPathCreateMutable();
            CGPathMoveToPoint(path, NULL, a->pts[0], a->pts[1]);
            for (int k = 1; k < a->npts; k++)
                CGPathAddLineToPoint(path, NULL, a->pts[2 * k], a->pts[2 * k + 1]);
            if (a->op == PMD85_ART_POLY) {
                CGPathCloseSubpath(path);
                fillStroke(ctx, path, a, p);
            } else if (setStroke(ctx, a->stroke, p)) {
                CGContextSetLineCap(ctx, kCGLineCapRound);
                CGContextSetLineWidth(ctx, a->lw);
                CGContextAddPath(ctx, path);
                CGContextStrokePath(ctx);
                CGContextSetLineCap(ctx, kCGLineCapButt);
            }
            CGPathRelease(path);
            break;
        }
        case PMD85_ART_TEXT:
            paintText(ctx, a, p);
            break;
        default:
            break;
        }
    }
}

/* ---- the views ---------------------------------------------------------------------- */

@interface PmdCtlFlippedView : NSView
@end
@implementation PmdCtlFlippedView
- (BOOL)isFlipped { return YES; }
@end

@class PmdSceneView;

/* What the views ask of the window. */
@interface PmdControllersWindow ()
- (void)paintScene:(int)scene in:(CGContextRef)ctx;
- (void)scene:(int)scene hover:(NSPoint)mm inside:(BOOL)inside;
- (void)scene:(int)scene press:(NSPoint)mm which:(int)which;
- (void)scene:(int)scene drag:(NSPoint)mm which:(int)which;
- (void)scene:(int)scene release:(int)which;
- (void)panelKeyDown:(NSEvent *)e;
- (void)panelKeyUp:(NSEvent *)e;
- (void)panelFlagsChanged:(NSEvent *)e;
@end

@interface PmdSceneView : PmdCtlFlippedView
@property (nonatomic, weak) PmdControllersWindow *owner;
@property (nonatomic) int scene;
@end

@implementation PmdSceneView {
    NSTrackingArea *_tracking;
    int _leftWhich;          /* the primary press's part: 0, or 1 for a Control-click */
}

- (BOOL)isOpaque { return NO; }
- (BOOL)acceptsFirstMouse:(NSEvent *)e { (void)e; return YES; }
- (BOOL)mouseDownCanMoveWindow { return NO; }
- (NSMenu *)menuForEvent:(NSEvent *)e { (void)e; return nil; }   /* the right button fires */

- (void)drawRect:(NSRect)dirty
{
    (void)dirty;
    CGContextRef ctx = [NSGraphicsContext currentContext].CGContext;
    [self.owner paintScene:self.scene in:ctx];
}

- (void)updateTrackingAreas
{
    [super updateTrackingAreas];
    if (_tracking) [self removeTrackingArea:_tracking];
    _tracking = [[NSTrackingArea alloc] initWithRect:self.bounds
        options:NSTrackingMouseMoved | NSTrackingMouseEnteredAndExited | NSTrackingActiveInActiveApp
          owner:self userInfo:nil];
    [self addTrackingArea:_tracking];
}

- (NSPoint)mm:(NSEvent *)e
{
    const NSPoint p = [self convertPoint:e.locationInWindow fromView:nil];
    return NSMakePoint(p.x / SCALE, p.y / SCALE);
}

- (void)mouseMoved:(NSEvent *)e { [self.owner scene:self.scene hover:[self mm:e] inside:YES]; }
- (void)mouseEntered:(NSEvent *)e { [self.owner scene:self.scene hover:[self mm:e] inside:YES]; }
- (void)mouseExited:(NSEvent *)e { [self.owner scene:self.scene hover:[self mm:e] inside:NO]; }

- (void)mouseDown:(NSEvent *)e
{
    _leftWhich = (e.modifierFlags & NSEventModifierFlagControl) ? 1 : 0;
    [self.owner scene:self.scene press:[self mm:e] which:_leftWhich];
}
- (void)mouseDragged:(NSEvent *)e { [self.owner scene:self.scene drag:[self mm:e] which:_leftWhich]; }
- (void)mouseUp:(NSEvent *)e { (void)e; [self.owner scene:self.scene release:_leftWhich]; }
- (void)rightMouseDown:(NSEvent *)e { [self.owner scene:self.scene press:[self mm:e] which:1]; }
- (void)rightMouseUp:(NSEvent *)e { (void)e; [self.owner scene:self.scene release:1]; }
@end

/* The panel takes the keys itself (no view here is a first responder). */
@interface PmdControllersPanel : NSPanel
@property (nonatomic, weak) PmdControllersWindow *owner;
@end

@implementation PmdControllersPanel
- (void)keyDown:(NSEvent *)e { [self.owner panelKeyDown:e]; }
- (void)keyUp:(NSEvent *)e { [self.owner panelKeyUp:e]; }
- (void)flagsChanged:(NSEvent *)e { [self.owner panelFlagsChanged:e]; }
/* Escape is the PMD's STOP (or Map's back-out), not "close the panel". */
- (void)cancelOperation:(id)sender { (void)sender; }
@end

/* ---- the window --------------------------------------------------------------------- */

@implementation PmdControllersWindow {
    pmd85session *_session;
    __weak PmdAppDelegate *_app;
    PmdControllersPanel *_panel;
    PmdCtlFlippedView *_content;
    PmdSceneView *_joys, *_kbd;
    NSPopUpButton *_padPopup[PMD85_JOYSTICKS];
    NSTextField *_padNote[PMD85_JOYSTICKS];
    NSButton *_mapButton, *_clearButton, *_defaultsButton;
    NSButton *_keyboardBox, *_bindingsBox;
    NSTextField *_hint;
    NSTimer *_timer;
    BOOL _placed, _showKbd;

    pmd85_controls_state _st, _drawnSt[2];
    pmd85_controls_view _view;        /* the joysticks' (hover, Map mode) */
    pmd85_controls_view _kview;       /* the keyboard's (hover) */
    pmd85_controls_view _drawnView[2];
    BOOL _dirty[2];

    /* what the mouse holds */
    unsigned _ptr[PMD85_JOYSTICKS];   /* the bits it holds on each joystick */
    int _dragPort;                    /* a stick the primary button drags, -1 none */
    float _dragCx, _dragCy, _dragR;   /* its dome (mm) */
    int _firePort[2];                 /* the K20 each part fires, -1 none */
    int _keyHeld;                     /* the cap the mouse holds, -1 none */

    /* Map mode */
    unsigned _swallowCode;            /* the key Map took, keyCode + 1: its repeats and release */
    unsigned _padGen;
    int _npadsListed;
    NSUInteger _saySerial;
}

- (instancetype)initWithSession:(pmd85session *)session app:(PmdAppDelegate *)app
{
    self = [super init];
    if (!self) return nil;
    _session = session;
    _app = app;
    _dragPort = -1;
    _firePort[0] = _firePort[1] = -1;
    _keyHeld = -1;
    pmd85session_controls_state(session, &_st);
    _view.show_bindings = pmd85session_get_int(session, "controllers_show_bindings", 0) > 0;
    _showKbd = pmd85session_get_int(session, "controllers_keyboard", 0) > 0;

    _panel = [[PmdControllersPanel alloc]
        initWithContentRect:NSMakeRect(0, 0, 400, 400)
                  styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                            NSWindowStyleMaskUtilityWindow
                    backing:NSBackingStoreBuffered
                      defer:NO];
    _panel.title = @"Controllers";
    /* floats above the machine's window, a full-screen one too */
    _panel.level = NSFloatingWindowLevel;
    _panel.collectionBehavior = NSWindowCollectionBehaviorFullScreenAuxiliary;
    _panel.releasedWhenClosed = NO;
    _panel.becomesKeyOnlyIfNeeded = NO;
    _panel.owner = self;
    _panel.delegate = self;

    _content = [[PmdCtlFlippedView alloc] initWithFrame:NSMakeRect(0, 0, 400, 400)];
    _content.autoresizesSubviews = NO;
    _panel.contentView = _content;

    _mapButton = [NSButton buttonWithTitle:@"Map" target:self action:@selector(toggleMap:)];
    _mapButton.toolTip = @"Bind a key or a gamepad button to a joystick's direction or fire";
    _clearButton = [NSButton buttonWithTitle:@"Clear" target:self action:@selector(clearBinding:)];
    _clearButton.toolTip = @"Take the picked target's key and button away";
    _defaultsButton = [NSButton buttonWithTitle:@"Defaults" target:self action:@selector(restoreDefaults:)];
    _defaultsButton.toolTip = @"Put every binding back";
    for (NSButton *b in @[ _mapButton, _clearButton, _defaultsButton ]) {
        b.refusesFirstResponder = YES;
        [_content addSubview:b];
    }

    _joys = [[PmdSceneView alloc] initWithFrame:NSZeroRect];
    _joys.owner = self;
    _joys.scene = PMD85_SCENE_JOYSTICKS;
    [_content addSubview:_joys];

    for (int p = 0; p < PMD85_JOYSTICKS; p++) {
        _padPopup[p] = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
        _padPopup[p].tag = p;
        _padPopup[p].target = self;
        _padPopup[p].action = @selector(padChanged:);
        _padPopup[p].toolTip = @"The gamepad that drives this joystick";
        _padPopup[p].refusesFirstResponder = YES;
        [_content addSubview:_padPopup[p]];
        _padNote[p] = [NSTextField labelWithString:@""];
        _padNote[p].font = [NSFont systemFontOfSize:NSFont.smallSystemFontSize];
        _padNote[p].textColor = NSColor.secondaryLabelColor;
        _padNote[p].alignment = NSTextAlignmentCenter;
        _padNote[p].lineBreakMode = NSLineBreakByTruncatingTail;
        [_content addSubview:_padNote[p]];
    }

    _keyboardBox = [NSButton checkboxWithTitle:@"Keyboard" target:self action:@selector(toggleKeyboard:)];
    _keyboardBox.state = _showKbd ? NSControlStateValueOn : NSControlStateValueOff;
    _bindingsBox = [NSButton checkboxWithTitle:@"Show bindings" target:self
                                        action:@selector(toggleBindings:)];
    _bindingsBox.state = _view.show_bindings ? NSControlStateValueOn : NSControlStateValueOff;
    for (NSButton *b in @[ _keyboardBox, _bindingsBox ]) {
        b.refusesFirstResponder = YES;
        [b sizeToFit];
        [_content addSubview:b];
    }

    _hint = [NSTextField wrappingLabelWithString:@""];
    _hint.font = [NSFont systemFontOfSize:NSFont.smallSystemFontSize];
    _hint.textColor = NSColor.secondaryLabelColor;
    _hint.alignment = NSTextAlignmentCenter;
    _hint.maximumNumberOfLines = 2;
    [_content addSubview:_hint];

    _kbd = [[PmdSceneView alloc] initWithFrame:NSZeroRect];
    _kbd.owner = self;
    _kbd.scene = PMD85_SCENE_KEYBOARD;
    [_content addSubview:_kbd];

    [[NSNotificationCenter defaultCenter] addObserver:self selector:@selector(occlusionChanged:)
                                                 name:NSWindowDidChangeOcclusionStateNotification
                                               object:_panel];
    [self relayout];
    [self updateHint];
    return self;
}

- (void)dealloc
{
    [[NSNotificationCenter defaultCenter] removeObserver:self];
    [_timer invalidate];
    _panel.delegate = nil;
}

/* ---- layout ------------------------------------------------------------------------- */

/* A new content size with the top-left corner where it was. */
- (void)fitPanel:(NSSize)size
{
    const NSRect frame = _panel.frame;
    NSRect content = [_panel contentRectForFrameRect:frame];
    if (NSEqualSizes(content.size, size)) return;
    content.size = size;
    NSRect next = [_panel frameRectForContentRect:content];
    next.origin.x = frame.origin.x;
    next.origin.y = NSMaxY(frame) - next.size.height;
    [_panel setFrame:next display:YES];
}

- (void)relayout
{
    float jw, jh, kw, kh;
    pmd85_controls_size(PMD85_SCENE_JOYSTICKS, _st.model, &jw, &jh);
    pmd85_controls_size(PMD85_SCENE_KEYBOARD, _st.model, &kw, &kh);
    const CGFloat jW = ceil(jw * SCALE), jH = ceil(jh * SCALE);
    const CGFloat kW = ceil(kw * SCALE), kH = ceil(kh * SCALE);
    const CGFloat width = fmax(fmax(jW, _showKbd ? kW : 0) + 2 * MARGIN, 2 * POPUP_W + 3 * MARGIN);
    const CGFloat inner = width - 2 * MARGIN;
    CGFloat y = 10;

    [_mapButton setFrame:NSMakeRect(MARGIN, y, 64, BTN_H)];
    [_clearButton setFrame:NSMakeRect(MARGIN + 70, y, 64, BTN_H)];
    [_defaultsButton setFrame:NSMakeRect(width - MARGIN - 84, y, 84, BTN_H)];
    y += BTN_H + 4;

    const CGFloat jx = floor((width - jW) / 2);
    [_joys setFrame:NSMakeRect(jx, y, jW, jH)];
    y += jH + 2;

    /* a gamepad picker under each K20, centred in the K20's half */
    for (int p = 0; p < PMD85_JOYSTICKS; p++) {
        const CGFloat cx = jx + jW * (p ? 0.75 : 0.25);
        [_padPopup[p] setFrame:NSMakeRect(floor(cx - POPUP_W / 2), y, POPUP_W, 25)];
        [_padNote[p] setFrame:NSMakeRect(floor(cx - POPUP_W / 2 - 10), y + 27, POPUP_W + 20, 16)];
    }
    y += 27 + 16 + 8;

    const CGFloat kbW = _keyboardBox.frame.size.width, bbW = _bindingsBox.frame.size.width;
    const CGFloat cx = floor((width - kbW - 16 - bbW) / 2);
    [_keyboardBox setFrameOrigin:NSMakePoint(cx, y)];
    [_bindingsBox setFrameOrigin:NSMakePoint(cx + kbW + 16, y)];
    y += 22 + 6;

    [_hint setFrame:NSMakeRect(MARGIN, y, inner, 30)];
    y += 30 + 4;

    _kbd.hidden = !_showKbd;
    if (_showKbd) {
        [_kbd setFrame:NSMakeRect(floor((width - kW) / 2), y, kW, kH)];
        y += kH + 4;
    } else {
        [_kbd setFrame:NSMakeRect(0, y, 0, 0)];
    }
    y += MARGIN - 4;

    [self fitPanel:NSMakeSize(width, y)];
    _content.frame = NSMakeRect(0, 0, width, y);
    _dirty[0] = _dirty[1] = YES;
    [_joys setNeedsDisplay:YES];
    [_kbd setNeedsDisplay:YES];
}

/* ---- painting ------------------------------------------------------------------------- */

- (void)paintScene:(int)scene in:(CGContextRef)ctx
{
    static pmd85_art art[PMD85_ART_MAX];
    Paint p;
    NSColor *fg = [NSColor.labelColor colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
    p.fg[0] = fg ? fg.redComponent : 0;
    p.fg[1] = fg ? fg.greenComponent : 0;
    p.fg[2] = fg ? fg.blueComponent : 0;
    p.fg[3] = fg ? fg.alphaComponent : 1;
    const int n = pmd85_controls_art(scene, &_st, scene == PMD85_SCENE_KEYBOARD ? &_kview : &_view,
                                     art, PMD85_ART_MAX);
    CGContextSaveGState(ctx);
    CGContextScaleCTM(ctx, SCALE, SCALE);
    paintArt(ctx, art, n, &p);
    CGContextRestoreGState(ctx);
}

/* ---- the hint line ------------------------------------------------------------------- */

- (void)updateHint
{
    if (_view.map == 0)
        _hint.stringValue = @"Drag a stick, click fire or a key; Shift, then RST resets. "
                            @"Right click (or Control-click) on a joystick fires.";
    else if (_view.map == 1)
        _hint.stringValue = @"Map: click a direction of a stick, or a fire button. Esc leaves Map.";
    else
        _hint.stringValue = [NSString stringWithFormat:@"%@: press a key or a gamepad button "
                                                       @"(Esc goes back)",
                             nsstr(pmd85_target_name(_view.map_target))];
    _clearButton.enabled = _view.map == 2;
    _dirty[0] = YES;
}

/* A message in the hint line for a few seconds (GNOME's toast). */
- (void)say:(NSString *)msg
{
    const NSUInteger serial = ++_saySerial;
    _hint.stringValue = msg;
    __weak PmdControllersWindow *weakSelf = self;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
        PmdControllersWindow *me = weakSelf;
        if (me && me->_saySerial == serial) [me updateHint];
    });
}

/* ---- Map mode -------------------------------------------------------------------- */

- (void)mapSet:(int)state target:(int)target
{
    if (state == 2) {
        _view.map_target = target;
        pmd85session_gamepad_capture_begin(_session);
    } else {
        pmd85session_gamepad_capture_cancel(_session);
    }
    _view.map = state;
    setButtonAccent(_mapButton, state != 0);
    _saySerial++;               /* a pending message gives way */
    [self updateHint];
}

- (void)bound:(NSString *)what stolen:(const char *)stolen
{
    NSString *target = nsstr(pmd85_target_name(_view.map_target));
    NSString *msg = stolen && stolen[0]
        ? [NSString stringWithFormat:@"%@ → %@ (taken from %@)", what, target, nsstr(stolen)]
        : [NSString stringWithFormat:@"%@ → %@", what, target];
    [self mapSet:1 target:-1];  /* armed again for the next one */
    [self say:msg];
}

- (void)bindKey:(uint32_t)usage
{
    char stolen[128] = "", name[32] = "";
    pmd85session_binding_set_key(_session, _view.map_target, usage, stolen, (int)sizeof stolen);
    pmd85session_key_name(usage, name, (int)sizeof name);
    [self bound:nsstr(name) stolen:stolen];
}

- (void)toggleMap:(id)sender
{
    (void)sender;
    if (_view.map == 0) {
        [self letGo];
        [self mapSet:1 target:-1];
    } else {
        [self mapSet:0 target:-1];
    }
}

- (void)clearBinding:(id)sender
{
    (void)sender;
    if (_view.map != 2) return;
    pmd85session_binding_clear(_session, _view.map_target);
    [self mapSet:1 target:-1];
    [self say:@"Cleared"];
}

- (void)restoreDefaults:(id)sender
{
    (void)sender;
    pmd85session_bindings_reset(_session);
    if (_view.map == 2) [self mapSet:1 target:-1];
    [self say:@"Every binding is back to its default"];
}

/* ---- the checks ------------------------------------------------------------------- */

- (void)toggleKeyboard:(id)sender
{
    (void)sender;
    _showKbd = _keyboardBox.state == NSControlStateValueOn;
    pmd85session_set_int(_session, "controllers_keyboard", _showKbd ? 1 : 0);
    if (!_showKbd && _keyHeld >= 0) {
        pmd85session_keyboard_press(_session, _keyHeld, 0);
        _keyHeld = -1;
    }
    [self relayout];
}

- (void)toggleBindings:(id)sender
{
    (void)sender;
    _view.show_bindings = _bindingsBox.state == NSControlStateValueOn;
    pmd85session_set_int(_session, "controllers_show_bindings", _view.show_bindings ? 1 : 0);
    _dirty[0] = YES;
}

/* ---- the mouse ---------------------------------------------------------------------- */

- (void)ptrApply:(int)port
{
    pmd85session_set_joystick(_session, port, _ptr[port]);
}

/* Fire is held while either part holds it on that K20. */
- (void)fireApply:(int)port
{
    const unsigned f = (_firePort[0] == port || _firePort[1] == port) ? PMD85SESSION_JOY_FIRE : 0;
    _ptr[port] = (_ptr[port] & ~(unsigned)PMD85SESSION_JOY_FIRE) | f;
    [self ptrApply:port];
}

/* Lets go of everything the mouse holds here. */
- (void)letGo
{
    for (int p = 0; p < PMD85_JOYSTICKS; p++) {
        if (_ptr[p]) {
            _ptr[p] = 0;
            [self ptrApply:p];
        }
    }
    _dragPort = -1;
    _firePort[0] = _firePort[1] = -1;
    if (_keyHeld >= 0) {
        pmd85session_keyboard_press(_session, _keyHeld, 0);
        _keyHeld = -1;
    }
    pmd85session_keyboard_release(_session);
}

- (void)scene:(int)scene hover:(NSPoint)mm inside:(BOOL)inside
{
    pmd85_controls_view *v = scene == PMD85_SCENE_KEYBOARD ? &_kview : &_view;
    if (inside)
        pmd85_controls_hit(scene, _st.model, (float)mm.x, (float)mm.y, &v->hover);
    else
        memset(&v->hover, 0, sizeof v->hover);
}

/* which: 0 the primary button, 1 the secondary (or a Control-click). */
- (void)scene:(int)scene press:(NSPoint)mm which:(int)which
{
    pmd85_hit h;
    const float x = (float)mm.x, y = (float)mm.y;
    pmd85_controls_hit(scene, _st.model, x, y, &h);

    if (scene == PMD85_SCENE_KEYBOARD) {
        if (_view.map || which || _keyHeld >= 0 ||
            (h.kind != PMD85_HIT_KEY && h.kind != PMD85_HIT_RESET))
            return;
        _keyHeld = h.key;
        if (pmd85session_keyboard_press(_session, h.key, 1))   /* Shift + RST */
            [_app resetMachine:nil];
        return;
    }

    if (h.kind == PMD85_HIT_NONE || !((_st.joysticks >> h.port) & 1)) return;
    if (_view.map) {
        int t = -1;
        if (h.kind == PMD85_HIT_STICK)
            t = pmd85_stick_target(h.port, x - h.cx, y - h.cy, h.r);
        else if (h.kind == PMD85_HIT_FIRE)
            t = PMD85_TARGET_JOY(h.port, PMD85_ACT_FIRE);
        if (t >= 0) [self mapSet:2 target:t];
        return;
    }
    if (which == 1 || h.kind == PMD85_HIT_FIRE) {
        if (_firePort[which] < 0) {
            _firePort[which] = h.port;
            [self fireApply:h.port];
        }
    } else if (h.kind == PMD85_HIT_STICK && _dragPort < 0) {
        _dragPort = h.port;
        _dragCx = h.cx;
        _dragCy = h.cy;
        _dragR = h.r;
        _ptr[h.port] = (_ptr[h.port] & PMD85SESSION_JOY_FIRE) |
                       pmd85_stick_from_vector(x - h.cx, y - h.cy, h.r);
        [self ptrApply:h.port];
    }
}

- (void)scene:(int)scene drag:(NSPoint)mm which:(int)which
{
    if (scene != PMD85_SCENE_JOYSTICKS || which != 0 || _dragPort < 0) return;
    _ptr[_dragPort] = (_ptr[_dragPort] & PMD85SESSION_JOY_FIRE) |
                      pmd85_stick_from_vector((float)mm.x - _dragCx, (float)mm.y - _dragCy, _dragR);
    [self ptrApply:_dragPort];
}

- (void)scene:(int)scene release:(int)which
{
    if (scene == PMD85_SCENE_KEYBOARD) {
        if (which == 0 && _keyHeld >= 0) {
            pmd85session_keyboard_press(_session, _keyHeld, 0);
            _keyHeld = -1;
        }
        return;
    }
    if (which == 0 && _dragPort >= 0) {
        _ptr[_dragPort] &= PMD85SESSION_JOY_FIRE;
        [self ptrApply:_dragPort];
        _dragPort = -1;
    }
    if (_firePort[which] >= 0) {
        const int p = _firePort[which];
        _firePort[which] = -1;
        [self fireApply:p];
    }
}

/* ---- keys ---------------------------------------------------------------------------- */

/* Option+F9 hides this; Option+F12 is the debugger, as in the main window. */
- (BOOL)appKey:(NSEvent *)e
{
    if (!(e.modifierFlags & NSEventModifierFlagOption) ||
        (e.modifierFlags & NSEventModifierFlagCommand))
        return NO;
    if (e.keyCode == 101 /* kVK_F9 */) {
        if (!e.isARepeat) [self toggle];
        return YES;
    }
    if (e.keyCode == 111 /* kVK_F12 */) {
        if (!e.isARepeat) [NSApp sendAction:@selector(toggleDebugger:) to:nil from:self];
        return YES;
    }
    return NO;
}

- (void)panelKeyDown:(NSEvent *)e
{
    if (_swallowCode && e.keyCode + 1u == _swallowCode) return;
    if ([self appKey:e]) return;
    if (_view.map && !e.isARepeat && !(e.modifierFlags & NSEventModifierFlagCommand)) {
        if (e.keyCode == 53 /* kVK_Escape */) {
            [self mapSet:(_view.map == 2 ? 1 : 0) target:-1];
            _swallowCode = e.keyCode + 1u;
            return;
        }
        if (_view.map == 2) {
            unsigned usage = 0;
            uint32_t keysym = 0, unicode = 0;
            _swallowCode = e.keyCode + 1u;
            PmdKeyFromEvent(e, &usage, &keysym, &unicode);
            if (!usage)
                [self say:@"That key can't be bound: pick another"];
            else if (!pmd85session_key_bindable(usage))
                [self say:@"Option and Command stay the app's keys: pick another"];
            else
                [self bindKey:usage];
            return;
        }
    }
    PmdForwardKey(_session, e, 1);
}

- (void)panelKeyUp:(NSEvent *)e
{
    if (_swallowCode && e.keyCode + 1u == _swallowCode) {
        _swallowCode = 0;
        return;
    }
    PmdForwardKey(_session, e, 0);
}

/* A modifier's position and whether it went down (the device-dependent
 * bits of modifierFlags say which side). */
static unsigned modifierUsage(NSEvent *e, BOOL *down)
{
    unsigned usage, bit;
    switch (e.keyCode) {
    case 56: usage = 0xE1; bit = 0x0002; break;   /* left Shift */
    case 60: usage = 0xE5; bit = 0x0004; break;   /* right Shift */
    case 59: usage = 0xE0; bit = 0x0001; break;   /* left Control */
    case 62: usage = 0xE4; bit = 0x2000; break;   /* right Control */
    case 58: usage = 0xE2; bit = 0x0020; break;   /* left Option */
    case 61: usage = 0xE6; bit = 0x0040; break;   /* right Option */
    case 55: usage = 0xE3; bit = 0x0008; break;   /* left Command */
    case 54: usage = 0xE7; bit = 0x0010; break;   /* right Command */
    default: return 0;
    }
    *down = (e.modifierFlags & bit) != 0;
    return usage;
}

- (void)panelFlagsChanged:(NSEvent *)e
{
    BOOL down = NO;
    const unsigned usage = modifierUsage(e, &down);
    if (_swallowCode && e.keyCode + 1u == _swallowCode) {
        if (!down) _swallowCode = 0;
        return;
    }
    /* Shift and Control bind; Option and Command are the app's */
    if (_view.map == 2 && usage && down) {
        if (!pmd85session_key_bindable(usage)) {
            [self say:@"Option and Command stay the app's keys: pick another"];
        } else {
            _swallowCode = e.keyCode + 1u;
            [self bindKey:usage];
            return;
        }
    }
    PmdForwardModifier(_session, e);
}

/* ---- the gamepads under the K20s ------------------------------------------------------- */

- (void)syncPads
{
    const int n = MIN(pmd85session_gamepad_count(_session), MAX_PADS);
    for (int p = 0; p < PMD85_JOYSTICKS; p++) {
        NSPopUpButton *pop = _padPopup[p];
        NSString *note = nil;
        int selected = 0;
        [pop removeAllItems];
        /* through the menu: two pads of one make have the same name */
        [pop.menu addItemWithTitle:@"Automatic" action:NULL keyEquivalent:@""];
        for (int i = 0; i < n; i++) {
            char name[96] = "";
            pmd85session_gamepad_name(_session, i, name, (int)sizeof name);
            [pop.menu addItemWithTitle:nsstr(name) action:NULL keyEquivalent:@""];
            if (pmd85session_gamepad_assignment(_session, i) == p) selected = i + 1;
            if (pmd85session_gamepad_effective_port(_session, i) == p && !note)
                note = [NSString stringWithFormat:@"Driven by %@", nsstr(name)];
        }
        [pop selectItemAtIndex:selected];
        _padNote[p].stringValue = note ?: (n ? @"No gamepad on it" : @"No gamepad connected");
        _padNote[p].toolTip = _padNote[p].stringValue;
    }
    _npadsListed = n;
    _padGen = pmd85session_gamepad_generation(_session);
}

- (void)padChanged:(NSPopUpButton *)sender
{
    const int port = (int)sender.tag;
    const int sel = (int)sender.indexOfSelectedItem;
    if (sel <= 0) {
        /* Automatic: the pads put on this joystick go back to automatic */
        for (int i = 0; i < _npadsListed; i++)
            if (pmd85session_gamepad_assignment(_session, i) == port)
                pmd85session_gamepad_assign(_session, i, -1);
    } else if (sel - 1 < _npadsListed) {
        pmd85session_gamepad_assign(_session, sel - 1, port);
    }
    [self syncPads];
}

/* ---- the frame timer ------------------------------------------------------------------- */

static BOOL joysChanged(const pmd85_controls_state *a, const pmd85_controls_state *b)
{
    return memcmp(a->held, b->held, sizeof a->held) || a->joysticks != b->joysticks ||
           a->joystick_interface != b->joystick_interface || a->pmd32 != b->pmd32 ||
           memcmp(a->bind, b->bind, sizeof a->bind);
}

- (void)tick
{
    pmd85_controls_state st;
    int button;
    pmd85session_controls_state(_session, &st);
    const BOOL modelChanged = st.model != _st.model;
    _st = st;
    if (modelChanged) [self relayout];
    if (_view.map == 2 && pmd85session_gamepad_capture_poll(_session, &button)) {
        char stolen[128] = "";
        pmd85session_binding_set_button(_session, _view.map_target, button, stolen,
                                        (int)sizeof stolen);
        [self bound:nsstr(pmd85_pad_button_name(button)) stolen:stolen];
    }
    if (pmd85session_gamepad_generation(_session) != _padGen) [self syncPads];
    /* repaint only what changed */
    if (_dirty[0] || joysChanged(&st, &_drawnSt[0]) ||
        memcmp(&_view, &_drawnView[0], sizeof _view)) {
        _drawnSt[0] = st;
        _drawnView[0] = _view;
        _dirty[0] = NO;
        [_joys setNeedsDisplay:YES];
    }
    if (_showKbd &&
        (_dirty[1] || memcmp(st.keys, _drawnSt[1].keys, sizeof st.keys) ||
         st.leds != _drawnSt[1].leds || st.running != _drawnSt[1].running ||
         st.model != _drawnSt[1].model || memcmp(&_kview, &_drawnView[1], sizeof _kview))) {
        _drawnSt[1] = st;
        _drawnView[1] = _kview;
        _dirty[1] = NO;
        [_kbd setNeedsDisplay:YES];
    }
}

/* The timer runs only while the panel is on screen and not occluded. */
- (void)updateTimer
{
    const BOOL want = _panel.isVisible && (_panel.occlusionState & NSWindowOcclusionStateVisible);
    if (want && !_timer) {
        __weak PmdControllersWindow *weakSelf = self;
        _timer = [NSTimer scheduledTimerWithTimeInterval:0.02 repeats:YES block:^(NSTimer *t) {
            (void)t;
            [weakSelf tick];
        }];
        _timer.tolerance = 0.004;
        _dirty[0] = _dirty[1] = YES;
    } else if (!want && _timer) {
        [_timer invalidate];
        _timer = nil;
    }
}

- (void)occlusionChanged:(NSNotification *)note
{
    (void)note;
    [self updateTimer];
}

/* ---- showing and hiding --------------------------------------------------------------- */

/* Hidden: Map disarmed, nothing held, no polling. */
- (void)quiesce
{
    if (_view.map) [self mapSet:0 target:-1];
    [self letGo];
    _swallowCode = 0;
    [_timer invalidate];
    _timer = nil;
}

- (void)show
{
    pmd85session_controls_state(_session, &_st);
    [self relayout];
    [self syncPads];
    [self updateHint];
    if (!_placed) {
        [_panel center];
        _placed = YES;
    }
    [_panel makeFirstResponder:nil];    /* the panel itself takes the keys */
    [_panel makeKeyAndOrderFront:nil];
    [self updateTimer];
}

- (void)hide
{
    [_panel orderOut:nil];
    [self quiesce];
}

- (void)toggle
{
    if (self.isVisible) [self hide];
    else [self show];
}

- (BOOL)isVisible
{
    return _panel.isVisible;
}

/* The mouse's and the keyboard's holds go with the key status (the main
 * window takes its own). */
- (void)windowDidResignKey:(NSNotification *)note
{
    (void)note;
    [self letGo];
    pmd85session_release_all(_session);
    _swallowCode = 0;
}

- (void)windowWillClose:(NSNotification *)note
{
    (void)note;
    [self quiesce];
}

@end
