/* android.h — `lordos-bridge android …`: the opt-in switch "like Flatpak", the image download, the guided Google Play
 * flow and the ARM translation profiles (docs/ANDROID.md §2, §4.1, §5.1).
 *
 * State lives in ~/.config/lordos-bridge/android.state (key value lines, 0600, written atomically). Downloads live in
 * ~/.local/share/lordos-bridge/android/downloads/ (0700). The state machine is pure (lb_android_next, lb_play_next) so
 * tests drive every transition; the command layer runs the steps through a backend (backend.h). */
#ifndef LB_ANDROID_H
#define LB_ANDROID_H

typedef enum { LB_A_OFF, LB_A_ENABLING, LB_A_ON, LB_A_DISABLING, LB_A_REMOVING } LbAState;
/* the steps of turning Android on, in order; a failed step is retried by running `enable` again */
typedef enum { LB_STEP_PKG, LB_STEP_BINDER, LB_STEP_IMAGES, LB_STEP_INSTALL, LB_STEP_TRANSLATOR, LB_STEP_BOOT, LB_STEP_DONE } LbStep;
typedef enum { LB_EV_ENABLE, LB_EV_STEP_OK, LB_EV_STEP_FAIL, LB_EV_DISABLE, LB_EV_REMOVE, LB_EV_STOPPED, LB_EV_REMOVED } LbEvent;
typedef enum { LB_P_NONE, LB_P_CONSENTED, LB_P_FETCHED, LB_P_INSTALLED, LB_P_REGISTERING, LB_P_REGISTERED } LbPlay;
typedef enum { LB_PE_CONSENT, LB_PE_FETCHED, LB_PE_INSTALLED, LB_PE_GSF, LB_PE_REGISTERED, LB_PE_REMOVE } LbPlayEvent;
typedef enum { LB_T_NONE, LB_T_GENERAL, LB_T_GAMES } LbProfile;

typedef struct {
    LbAState state;
    LbStep step;
    char backend[16];                   /* lord-droid | waydroid */
    LbProfile profile;
    int translator_installed;
    LbPlay play;
    char gsf[24];                       /* digits only, validated */
    char error[200];
} LbAndroid;

void lb_android_init(LbAndroid *a);
/* apply an event; 0 and *a updated, or -1 if the event is not allowed in this state (*a unchanged) */
int lb_android_next(LbAndroid *a, LbEvent ev);
/* the Google Play sub-machine; needs Android on except for REMOVE. 0 ok, -1 refused */
int lb_play_next(LbAndroid *a, LbPlayEvent ev);

const char *lb_state_name(LbAState s);
const char *lb_step_name(LbStep s);
const char *lb_play_name(LbPlay p);
const char *lb_profile_name(LbProfile p);
int lb_profile_parse(const char *s, LbProfile *p);

/* serialise / parse the state file's text; parse returns 0 ok, -1 on any unknown value (the file is then not used) */
int lb_android_format(const LbAndroid *a, char *out, int n);
int lb_android_parse(const char *text, LbAndroid *a);

/* `lordos-bridge android <args>`; returns the exit code */
int lb_android_main(int argc, char **argv);

#endif
