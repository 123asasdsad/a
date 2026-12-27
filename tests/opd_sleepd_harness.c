// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host harness for tools/tablet/opd-sleepd/opd-sleepd.c: its main loop runs against a scripted screen and stand-ins for
// the kernel, powerd and launchd calls, and the harness prints how often it asked for a sleep.
//
//   opd_sleepd_harness <script> [sleep]
//   sleep: macOS's system sleep time on battery in minutes (1), 0 = never, - = powerd's settings cannot be read
//   script: one step per character, in order
//     L  the panel lights up                O  it goes off by the power key or the cover
//     M  it goes off because macOS turned its display off       N  as O, on a kernel without screen_off_for_mac
//     D  as M, but screen_off_for_mac still reads 0 at the first look after the change
//     C  the cover closes on a panel that is off: a change of the screen state with the panel still off
// Every step stays for one timed wait of the daemon; the script's end ends the daemon.
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/ps/IOPSKeys.h>
#include <IOKit/ps/IOPowerSources.h>
#include <IOKit/pwr_mgt/IOPMLib.h>
#include <dlfcn.h>
#include <errno.h>
#include <libproc.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/proc.h>
#include <sys/sysctl.h>
#include <time.h>
#include <unistd.h>

static const char *gScript = "";
static size_t gStep = 0;
static unsigned gTicks = 0, gSleeps = 0, gLooks = 0;

static uint32_t stepState(size_t i) {   // bit 0 = off, above it the count of changes
    return (uint32_t)i << 1 | (gScript[i] == 'L' ? 0u : 1u);
}

static int fake_sysctlbyname(const char *name, void *old, size_t *oldlen, void *newp, size_t newlen) {
    (void)newlen;
    if (strcmp(name, "kern.opd2515.screen_wait") == 0) {
        const uint32_t *ask = newp;
        for (;;) {
            if (gScript[gStep] == '\0') { errno = EIO; return -1; }
            if (stepState(gStep) != ask[0]) { *(uint32_t *)old = stepState(gStep); return 0; }
            if (ask[1] != 0u && gTicks == 0u) { gTicks = 1u; *(uint32_t *)old = ask[0]; return 0; }   // the wait timed out
            gStep++;
            gTicks = 0u;
            gLooks = 0u;
        }
    }
    if (strcmp(name, "kern.opd2515.screen_off_for_mac") == 0) {
        if (gScript[gStep] == 'N') { errno = ENOENT; return -1; }
        const char step = gScript[gStep];
        *(int *)old = step == 'M' || (step == 'D' && gLooks++ > 0u);
        *oldlen = sizeof(int);
        return 0;
    }
    if (strcmp(name, "kern.opd2515.sleep_status") == 0) {
        strlcpy(old, "stage=2 ready", *oldlen);
        return 0;
    }
    errno = ENOENT;
    return -1;
}
static io_connect_t fake_find(mach_port_t port) { (void)port; return 1; }
static IOReturn fake_sleep_system(io_connect_t pm) { (void)pm; gSleeps++; return kIOReturnSuccess; }
static CFTypeRef fake_ps_info(void) { return CFSTR("power sources"); }
static CFStringRef fake_ps_type(CFTypeRef info) { (void)info; return CFSTR(kIOPMBatteryPowerKey); }
static IOReturn fake_assertions(CFDictionaryRef *all) { *all = NULL; return kIOReturnSuccess; }
static kern_return_t fake_matching(mach_port_t port, CFDictionaryRef match, io_iterator_t *it) {
    (void)port; if (match) CFRelease(match); *it = IO_OBJECT_NULL; return KERN_FAILURE;
}
static int fake_listpids(void *buf, int size) { (void)buf; (void)size; return 0; }
static const char *gSleepMinutes = "1";
static CFDictionaryRef fake_copy_prefs(void) {
    const long minutes = atol(gSleepMinutes);
    CFNumberRef value = CFNumberCreate(NULL, kCFNumberLongType, &minutes);
    const void *timerKey = CFSTR("System Sleep Timer"), *timer = value;
    CFDictionaryRef profile = CFDictionaryCreate(NULL, &timerKey, &timer, 1, &kCFTypeDictionaryKeyCallBacks,
                                                 &kCFTypeDictionaryValueCallBacks);
    const void *sourceKey = CFSTR(kIOPMBatteryPowerKey), *source = profile;
    CFDictionaryRef prefs = CFDictionaryCreate(NULL, &sourceKey, &source, 1, &kCFTypeDictionaryKeyCallBacks,
                                               &kCFTypeDictionaryValueCallBacks);
    CFRelease(profile);
    CFRelease(value);
    return prefs;
}
static void *fake_dlsym(void *handle, const char *name) {
    (void)handle;
    return strcmp(name, "IOPMCopyActivePMPreferences") == 0 && strcmp(gSleepMinutes, "-") != 0 ? (void *)fake_copy_prefs : NULL;
}
static unsigned fake_sleep(unsigned s) { (void)s; return 0; }
static int fake_usleep(useconds_t us) { (void)us; return 0; }

#define sysctlbyname fake_sysctlbyname
#define dlsym fake_dlsym
#define IOPMFindPowerManagement fake_find
#define IOPMSleepSystem fake_sleep_system
#define IOPSCopyPowerSourcesInfo fake_ps_info
#define IOPSGetProvidingPowerSourceType fake_ps_type
#define IOPMCopyAssertionsByProcess fake_assertions
#define IOServiceGetMatchingServices fake_matching
#define proc_listallpids fake_listpids
#define sleep fake_sleep
#define usleep fake_usleep
#define main sleepd_main
#include "../tools/tablet/opd-sleepd/opd-sleepd.c"
#undef main

int main(int argc, char **argv) {
    if (argc != 2 && argc != 3) return 2;
    gScript = argv[1];
    if (argc == 3) gSleepMinutes = argv[2];
    char *args[] = { "opd-sleepd", NULL };
    optind = 1;
    (void)sleepd_main(1, args);
    printf("sleeps=%u\n", gSleeps);
    return 0;
}
