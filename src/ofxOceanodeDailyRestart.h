//
//  ofxOceanodeDailyRestart.h
//
//  The Config menu's Daily Restart: telling when the clock reaches the chosen
//  time, and restarting the computer. Header-only and standard library alone,
//  so existing host projects pick it up without being regenerated and the
//  tests can include it. docs/daily-restart.md describes the feature.
//

#ifndef ofxOceanodeDailyRestart_h
#define ofxOceanodeDailyRestart_h

#include <cstdlib>
#include <ctime>
#include <string>
#ifndef _WIN32
#include <unistd.h>
#endif

namespace ofxOceanodeDailyRestart {

constexpr int secondsPerDay = 24 * 60 * 60;
// A restart whose time went by longer ago than this is skipped until the next
// day: the computer was asleep, or the app was stalled, at that time. Longer
// than the minute between two looks at the clock.
constexpr int lateLimitSeconds = 120;

// The local time of day, in seconds since midnight.
inline int secondsOfDay(){
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    return local.tm_hour * 3600 + local.tm_min * 60 + local.tm_sec;
}

// True when the clock went from before target to target or later between two
// looks at it (all three in seconds since midnight). An app that starts at or
// after the target has no earlier look, so a computer that is back up within
// the same minute does not restart again.
inline bool reached(int previous, int now, int target){
    const auto wrap = [](int seconds){ return (seconds % secondsPerDay + secondsPerDay) % secondsPerDay; };
    const int elapsed = wrap(now - previous);    // between the two looks
    const int sinceTarget = wrap(now - target);  // how long ago the target was
    // More than half a day between two looks is the clock set backwards.
    return elapsed > 0 && elapsed < secondsPerDay / 2 && sinceTarget < elapsed && sinceTarget < lateLimitSeconds;
}

// Whether this computer lets the app restart it against the will of other
// apps. On macOS that takes a sudoers rule for "/sbin/shutdown -r now".
// Starts a process: not for every frame.
inline bool forcedRestartAvailable(){
#if defined(__APPLE__)
    return std::system("/usr/bin/sudo -n -l /sbin/shutdown -r now >/dev/null 2>&1") == 0;
#else
    return true; // Windows' "shutdown /f" and Linux's "systemctl reboot -i" need no extra rights.
#endif
}

#ifndef _WIN32
inline std::string shellQuoted(const std::string& text){
    std::string quoted = "'";
    for(char c : text) quoted += c == '\'' ? std::string("'\\''") : std::string(1, c);
    return quoted + "'";
}
#endif

// Starts the restart of the computer and returns at once; the caller then
// quits the app. On macOS and Linux a detached shell waits for the app to be
// gone (an app that is still open can cancel a restart), asks the system to
// restart and, if the computer is still up graceSeconds later, forces it.
// What it did is written to logFile. False if nothing could be started.
inline bool start(const std::string& logFile, int graceSeconds = 60){
#if defined(_WIN32)
    (void)logFile; (void)graceSeconds;
    return std::system("shutdown /r /f /t 10") == 0;
#else
    // $1: the app's process id, $2: graceSeconds, $3: logFile.
    std::string script = R"(
( : >"$3" ) 2>/dev/null && exec >"$3" 2>&1
echo "$(date) Daily restart: waiting for Oceanode (pid $1) to quit"
n=0
while kill -0 "$1" 2>/dev/null; do
    n=$((n+1))
    if [ $n -gt 40 ]; then
        echo "$(date) Oceanode did not quit in 20 s: killing it"
        kill -9 "$1"
        break
    fi
    sleep 0.5
done
)";
#if defined(__APPLE__)
    script += R"(
echo "$(date) Asking macOS to restart"
( /usr/bin/osascript -e 'tell application "System Events" to restart'; echo "$(date) osascript returned $?" ) &
sleep "$2"
echo "$(date) Still running after $2 s: forcing the restart"
/usr/bin/sudo -n /sbin/shutdown -r now
echo "$(date) sudo returned $?: no forced restart without the sudoers rule of docs/daily-restart.md"
)";
#else
    script += R"(
echo "$(date) Restarting the computer"
systemctl reboot -i || sudo -n shutdown -r now
echo "$(date) Restart command returned $?"
)";
#endif
    const std::string command = "nohup /bin/sh -c " + shellQuoted(script) + " oceanodeDailyRestart "
        + std::to_string(static_cast<long>(getpid())) + " " + std::to_string(graceSeconds) + " "
        + shellQuoted(logFile) + " >/dev/null 2>&1 &";
    return std::system(command.c_str()) == 0;
#endif
}

}

#endif /* ofxOceanodeDailyRestart_h */
