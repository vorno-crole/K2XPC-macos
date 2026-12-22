// macOS: tells the system that kz2 is a latency-critical, user-initiated activity for as long as it runs. Without it macOS may treat the game
// as idle (App Nap, most of all without a visible window) and coalesce its timers: the engine and the renderer hand frames to each other
// through short waits, and delays of tens of milliseconds appeared with every thread idle (docs/MACOS.md). The display may still sleep.
#import <Foundation/Foundation.h>
void kz_mac_latency_critical() {
    static id activity = [[NSProcessInfo processInfo] beginActivityWithOptions:(NSActivityUserInitiatedAllowingIdleSystemSleep | NSActivityLatencyCritical)
                                                                        reason:@"Killzone 2 is running"];
    (void)activity;
}
