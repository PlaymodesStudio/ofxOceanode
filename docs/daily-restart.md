# Daily Restart

Config menu, Autorun section. With **Daily Restart** ticked, Oceanode restarts
the computer every day at the chosen hour and minute. It is meant for
unattended installations: add the app to the Login Items and enable Autorun,
and each day starts from a fresh boot with the show preset loaded.

Press **Save Config** to keep the setting; it lives in `config/config.json` as
`dailyRestartEnabled`, `dailyRestartHour` (0 to 23) and `dailyRestartMinute`
(0 to 59).

## What happens at the restart time

1. Oceanode reads the clock once a minute. When it goes from before the
   restart time to it, a window counts down 60 seconds, with **Cancel** and
   **Restart Now**. So the restart begins up to two minutes after the set time.
2. Oceanode starts a small detached shell and quits, **without saving the open
   preset** and without the unsaved-changes dialog.
3. The shell waits for Oceanode to be gone (after 20 seconds it kills it),
   then asks the system to restart.
4. macOS only: if the computer is still up 60 seconds later, because another
   app refused to quit, the shell forces the restart with
   `sudo -n /sbin/shutdown -r now`. This needs the one-time setup below.

The shell writes what it did to `config/dailyRestart.log` in the data folder.

The restart is skipped for the day when Oceanode is not running at that time,
or when the time went by more than two minutes ago (the computer was asleep).
An app that starts at or just after the restart time does not restart again.

**Test Restart Now...** starts the same countdown at once. Use it when setting
up a computer.

## Setting up a Mac

- **Login item**: System Settings, General, Login Items: add the app.
- **Automatic login**: System Settings, Users & Groups. FileVault must be off,
  or the Mac stops at the unlock screen after the restart.
- **Reopen windows**: untick "Reopen windows when logging back in" in the
  restart dialog once, or other apps (and a second Oceanode) come back.
- **Automation permission**: the first restart makes macOS ask whether the app
  may control System Events. Allow it. Run *Test Restart Now...* once to get
  this prompt out of the way.
- **Forced restart** (optional, recommended): let the show user run exactly
  this one command as root without a password. In Terminal:

  ```bash
  sudo visudo -f /etc/sudoers.d/oceanode-restart
  ```

  and write this line, with the user's short name in place of `showuser`:

  ```
  showuser ALL=(root) NOPASSWD: /sbin/shutdown -r now
  ```

  Without it the menu shows "Other apps can block this restart."

## Other systems

Windows runs `shutdown /r /f /t 10`, which is always forced. Linux runs
`systemctl reboot -i`. Neither has been tried yet.

## Code

- `src/ofxOceanodeDailyRestart.h`: the clock rule (`reached()`), the check for
  the sudoers rule and the restart itself. Header-only, standard library alone.
- `ofxOceanodeAppConfig`: the three settings and the menu.
- `ofxOceanode::updateDailyRestart()` and `drawDailyRestartCountdown()`: the
  clock check, the countdown window and quitting.
- `tests/app_config_regression.py` covers the settings and `reached()`.
