/*
 * settings_test: every pane of the Settings window is laid out cleanly; what
 * applies at once does; changes that wait for the window restart once when it
 * closes; and the controls still work when it is opened again. After the CoCo
 * app's.
 *
 *   settings_test [folder]     also saves each pane as a PNG, light and dark
 *
 * Copyright (C) 2026 Thomas Cherryhomes, FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#import "SettingsWindow.h"
#import "settings/SettingsChecks.h"

#include <string.h>

/* The pane's info icons; bare counts those with no text to show. */
static int infoIcons(NSView *view, int *bare)
{
    int n = 0;
    if ([view.identifier isEqual:PmdInfoIcon]) {
        n++;
        if (view.toolTip.length < 40) (*bare)++;
    }
    for (NSView *sub in view.subviews) n += infoIcons(sub, bare);
    return n;
}

static void test(BOOL window, NSString *config, NSString *data, NSString *folder)
{
    pmd85session_paths paths;
    memset(&paths, 0, sizeof paths);
    paths.config_dir = config.fileSystemRepresentation;
    paths.data_dir = data.fileSystemRepresentation;
    paths.fujinet_lib = "";
    pmd85session *session = pmd85session_new(&paths);
    check(session != NULL, @"a session");
    if (!session) return;

    __block int restarts = 0, displays = 0, opened = 0, chosen = 0;
    PmdSettingsWindow *settings = [[PmdSettingsWindow alloc] initWithSession:session];
    settings.onRestart = ^{ restarts++; };
    settings.onDisplay = ^{ displays++; };
    settings.onControls = ^(BOOL open) { opened += open; };
    settings.onChooseModule = ^(NSWindow *parent, void (^done)(BOOL)) {
        (void)parent;
        chosen++;
        done(NO);
    };

    checkPanes(settings, window, folder, @"pmd85");
    {
        int bare = 0;
        const int n = infoIcons([settings paneWithoutWindow:@"Input"], &bare) +
                      infoIcons([settings paneWithoutWindow:@"Video"], &bare);
        check(n == 6 && bare == 0, [NSString stringWithFormat:
            @"the long hints have an info icon with the whole text: %d icons, %d bare", n, bare]);
    }
    if (window) {
        [settings showPane:@"Video"];
        check(choose(settings.pane, @"Integer scale") && displays == 1 &&
              pmd85session_get_int(session, "aspect_mode", 0) == 2, @"the aspect ratio applies at once");
        check(choose(settings.pane, @"Smooth") && displays == 2 &&
              pmd85session_get_int(session, "scaling", 0) == 2, @"so does the scaling");
        [settings showPane:@"Audio"];
        check(toggle(settings.pane, @"Sound") && !pmd85session_get_int(session, "enable_audio", 1),
              @"the sound switches at once");
        [settings showPane:@"Machine"];
        check(toggle(settings.pane, @"Tape sound") && pmd85session_get_int(session, "tape_sound", 0),
              @"the tape sound applies at once");
        check(shows(settings.pane, @"None chosen"), @"no module file says so");
        check(toggle(settings.pane, @"Choose\u2026") && chosen == 1, @"Choose... asks for a module");
        [settings showPane:@"Input"];
        check(choose(settings.pane, @"Natural") && pmd85session_key_mode(session) == 1,
              @"the key mode applies at once");
        check(toggle(settings.pane, @"Left stick steers") &&
              !pmd85session_get_int(session, "analog_stick", 1), @"so does the left stick");
        [settings.window close];
        check(restarts == 0, @"what applies at once restarts nothing");

        [settings showPane:@"FujiNet"];
        check(toggle(settings.pane, @"Use external FujiNet") && restarts == 0,
              @"nothing restarts while the window is open");
        check(enterText(settings.pane, @"10.0.0.2:11532") &&
              !strcmp(pmd85session_get_str(session, "fujinet_external_addr", ""), "10.0.0.2:11532"),
              @"the external FujiNet's address is kept");
        [settings.window close];
        check(restarts == 1, @"closing restarts once");
        [settings showPane:@"Input"];
        check(toggle(settings.pane, @"Open Controllers") && opened == 1,
              @"the Input pane works after the window was closed");
        [settings.window close];
        check(restarts == 1, @"closing with nothing to apply restarts nothing");
    }
    pmd85session_free(session);
}

int main(int argc, const char *argv[])
{
    return settingsTestMain(argc, argv, test);
}
