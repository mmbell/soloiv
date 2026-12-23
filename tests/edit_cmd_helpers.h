/* edit_cmd_helpers.h
 *
 * Shared helpers for tests that drive the editor's text command path on a
 * real fixture ray, the way se_process_data / dd_edd do:
 *
 *   text -> se_text_to_ssms -> se_interpret_commands -> se_perform_cmds
 *
 * Going through the text path (rather than hand-building struct ui_command
 * arrays) means keyword abbreviation, syntactic-sugar removal, template
 * lookup and token typing are all exercised along with the handler.
 *
 * The one-time list ("once") and the for-each-ray list ("fer") are separate,
 * exactly as in the editor.  Everything here works on the global editor state
 * (return_sed_stuff()), so call edcmd_reset_seds() between independent cases.
 *
 * All of this needs the GTK app runner (test_app_runner.h) to have brought
 * the application up first.
 */

#ifndef EDIT_CMD_HELPERS_H
#define EDIT_CMD_HELPERS_H

struct dd_general_info;
struct solo_edit_stuff;

/* Which command list. */
typedef enum { EDCMD_ONCE = 0, EDCMD_FER = 1 } EdcmdList;

/* Load a sweep file into window `win` (backend chosen by `source_fmt`,
 * CFRADIAL_FMT forces the Radx reader) and absorb the header.  Returns the
 * dgi; *nrays gets the ray count (may be NULL). */
struct dd_general_info *edcmd_load_sweep(int win, const char *dir,
                                         const char *file, int source_fmt,
                                         int *nrays);

/* Absorb the next ray of the loaded sweep; returns dd_absorb_ray_info(). */
int edcmd_next_ray(struct dd_general_info *dgi);

/* Restore the editor's documented defaults (see return_sed_stuff) for every
 * setting the one-time commands touch, point the editor at `win`, and clear
 * punt / finish_up / complaints.  Installs the all-ones boundary mask and a
 * cleared bad-flag mask sized for the sweep in `win`. */
struct solo_edit_stuff *edcmd_reset_seds(int win);

/* Parse `text` into the given list.  Returns se_interpret_commands()' ok flag
 * (YES when every line parsed); *ncmds is the number of parsed commands. */
int edcmd_interpret(EdcmdList which, const char *text, int *ncmds);

/* Perform the already-interpreted list on the current ray.  When
 * `final_pass` is true, also does the finish_up pass dd_edd makes after the
 * last ray (and frees running-average queues). */
void edcmd_perform(EdcmdList which, int ncmds, int final_pass);

/* interpret + perform in one go.  Returns the interpret ok flag. */
int edcmd_run(EdcmdList which, const char *text);

/* Raw gate values (as stored, scaled shorts) of field `name` in the current
 * ray.  Returns NULL when the field is absent. */
short *edcmd_field_data(struct dd_general_info *dgi, const char *name,
                        short *bad);

/* Number of gates in the current ray (clip_gate + 1). */
int edcmd_ngates(struct dd_general_info *dgi);

/* Physical value -> the stored short for field `name` (its scale and bias,
 * rounded the way the editor's DD_SCALE does). */
short edcmd_scale(struct dd_general_info *dgi, const char *name, double phys);

/* Oracle for remove-surface: the first gate it must remove on the current
 * (downward-pointing) ray, from the closed-form geometry in
 * se_ac_surface_tweak.  agl_m and bw_deg are the file's own AGL [m] and
 * vertical beam width [deg]; gate_shift is the surface-gate-shift setting.
 * Returns -1 if the ground is not intersected within range (nothing is
 * removed). */
int edcmd_expected_surface_gate(struct dd_general_info *dgi, double agl_m,
                                double bw_deg, int gate_shift);

/* ---- physical-unit access, for oracles written in m/s, dBZ, ... --------- */

/* Establish field `name` (copying DBZ's descriptor when it is new), give it
 * this scale and bias, and fill the current ray with bad flags. Fields made
 * here disappear with the next edcmd_load_sweep. */
void edcmd_make_field(struct dd_general_info *dgi, const char *name,
                      float scale, float bias);

/* Store one gate; NAN stores the field's bad flag. Independent of the
 * production scaling macros: lround(phys * scale + bias). */
void edcmd_set(struct dd_general_info *dgi, const char *name, int gate,
               double phys);
/* Fill the whole ray / read one gate back (NAN when it is bad). */
void edcmd_fill(struct dd_general_info *dgi, const char *name, double phys);
double edcmd_get(struct dd_general_info *dgi, const char *name, int gate);
/* Half the field's quantum plus a little: the tolerance for edcmd_get. */
double edcmd_tol(struct dd_general_info *dgi, const char *name);

/* Report a mismatch between gate value and `want` (NAN = bad) as a message
 * on stderr; returns 0 on match, 1 on mismatch, so callers can count. */
int edcmd_expect(struct dd_general_info *dgi, const char *what,
                 const char *name, int gate, double want);

/* Restrict edits to gates [g1, g2] of the current ray, as a boundary would.
 * edcmd_reset_seds() lifts the restriction. */
void edcmd_set_boundary(int g1, int g2);

#endif /* EDIT_CMD_HELPERS_H */
