/* edit_cmd_helpers.c -- see edit_cmd_helpers.h */

#include <gtk/gtk.h>
#include <math.h>
#include <string.h>

#include "dorade_headers.h"
#include "dd_defines.h"
#include "solo_editor_structs.h"
#include "edit_cmd_helpers.h"
#include "ui.h"
#include "soloiv_core_gtk_protos.h"
#include "s2_protos.h"
#include "soloedit_protos.h"

extern GString *gs_complaints;

struct dd_general_info *edcmd_load_sweep(int win, const char *dir,
                                         const char *file, int source_fmt,
                                         int *nrays)
{
    struct dd_general_info *dgi = dd_window_dgi(win);
    int n;

    g_strlcpy(dgi->directory_name, dir, sizeof(dgi->directory_name));
    g_strlcpy(dgi->sweep_file_name, file, sizeof(dgi->sweep_file_name));
    dgi->source_fmt = source_fmt;
    n = dd_absorb_header_info(dgi);
    if (nrays) *nrays = n;
    return dgi;
}

int edcmd_next_ray(struct dd_general_info *dgi)
{
    return dd_absorb_ray_info(dgi);
}

int edcmd_ngates(struct dd_general_info *dgi)
{
    return dgi->clip_gate + 1;
}

struct solo_edit_stuff *edcmd_reset_seds(int win)
{
    struct solo_edit_stuff *seds = return_sed_stuff();
    struct dd_general_info *dgi = dd_window_dgi(win);
    int nc = dgi->clip_gate + 1;

    /* every setting the one-time commands write, back to the documented
     * defaults of return_sed_stuff() (zero where it sets nothing) */
    seds->BB_avg_count = 4;
    seds->BB_max_neg_folds = 999;
    seds->BB_max_pos_folds = 999;
    seds->BB_init_on = 0;
    seds->a_speckle = 3;
    seds->freckle_threshold = 5.0;
    seds->freckle_avg_count = 5;
    seds->sidelobe_ring_gate_count = 3;
    seds->optimal_beamwidth = 0;
    seds->surface_gate_shift = -3;
    seds->surface_shift = 0;
    seds->first_good_gate = 0;
    seds->gates_of_shift = 0;
    seds->gate_diff_interval = 0;
    seds->nyquist_velocity = 0;
    seds->min_bad_count = 0;
    seds->notch_shear = 0;
    seds->notch_max = 0;
    seds->ew_wind = seds->ns_wind = seds->ud_wind = 0;
    seds->deglitch_radius = 0;
    seds->deglitch_threshold = 0;
    seds->deglitch_min_bins = 0;

    seds->se_frame = win;
    seds->punt = NO;
    seds->finish_up = NO;
    seds->modified = NO;
    seds->process_ray_count = 1;
    seds->boundary_exists = NO;
    seds->use_boundary = NO;

    if (nc + 1 > seds->max_gates)
        se_malloc_flagged_arrays(seds, nc + 1);
    seds->boundary_mask = seds->all_ones_array;
    seds->bad_flag_mask = seds->bad_flag_mask_array;
    memset(seds->bad_flag_mask_array, 0,
           seds->max_gates * sizeof(*seds->bad_flag_mask_array));

    se_push_all_ssms(&seds->fer_cmds);
    se_push_all_ssms(&seds->once_cmds);
    seds->num_fer_cmds = seds->num_once_cmds = 0;
    g_string_truncate(gs_complaints, 0);
    return seds;
}

int edcmd_interpret(EdcmdList which, const char *text, int *ncmds)
{
    struct solo_edit_stuff *seds = return_sed_stuff();
    struct solo_str_mgmt **top = (which == EDCMD_FER) ? &seds->fer_cmds
                                                       : &seds->once_cmds;
    struct ui_cmd_mgmt *first = (which == EDCMD_FER) ? seds->first_fer_cmd
                                                      : seds->first_oto_cmd;
    char *copy = g_strdup(text);
    int n = 0, ok = YES;

    se_push_all_ssms(top);
    if (se_text_to_ssms(copy, top))
        ok = se_interpret_commands(*top, first, &n);
    g_free(copy);
    if (which == EDCMD_FER) seds->num_fer_cmds = n;
    else seds->num_once_cmds = n;
    if (ncmds) *ncmds = n;
    return ok;
}

void edcmd_perform(EdcmdList which, int ncmds, int final_pass)
{
    struct solo_edit_stuff *seds = return_sed_stuff();
    struct ui_cmd_mgmt *first = (which == EDCMD_FER) ? seds->first_fer_cmd
                                                      : seds->first_oto_cmd;

    seds->finish_up = NO;
    seds->punt = NO;
    se_perform_cmds(first, ncmds);
    if (final_pass && !seds->punt) {
        seds->finish_up = YES;
        se_perform_cmds(first, ncmds);
        seds->finish_up = NO;
        se_free_raqs();
    }
}

int edcmd_run(EdcmdList which, const char *text)
{
    int n = 0;
    int ok = edcmd_interpret(which, text, &n);
    if (ok)
        edcmd_perform(which, n, which == EDCMD_FER);
    return ok;
}

short edcmd_scale(struct dd_general_info *dgi, const char *name, double phys)
{
    char buf[16];
    int fn;

    g_strlcpy(buf, name, sizeof(buf));
    fn = dd_find_field(dgi, buf);
    g_assert_cmpint(fn, >=, 0);
    return (short)DD_SCALE2(phys, dgi->dds->parm[fn]->parameter_scale,
                            dgi->dds->parm[fn]->parameter_bias);
}

int edcmd_expected_surface_gate(struct dd_general_info *dgi, double agl_m,
                                double bw_deg, int gate_shift)
{
    double half_vbw = 0.5 * bw_deg * M_PI / 180.;
    double earthr = dd_earthr(dd_latitude(dgi)) * 1000.;     /* m */
    double e2 = dgi->dds->ra->elevation - half_vbw;           /* rad */
    double t = tan(e2), range1;
    double maxr = dgi->dds->celvc->dist_cells[dgi->clip_gate];
    int g;

    range1 = (-agl_m / sin(e2)) * (1. + agl_m / (2. * earthr * t * t));
    if (range1 < 0 || range1 > maxr)
        return -1;
    g = dd_cell_num(dgi->dds, 0, range1) + gate_shift;
    return g < 0 ? 0 : g;
}

short *edcmd_field_data(struct dd_general_info *dgi, const char *name,
                        short *bad)
{
    char buf[16];
    int fn;

    g_strlcpy(buf, name, sizeof(buf));
    fn = dd_find_field(dgi, buf);
    if (fn < 0) return NULL;
    if (bad) *bad = dgi->dds->parm[fn]->bad_data;
    return (short *)dgi->dds->qdat_ptrs[fn];
}

/* ---- physical-unit access ---- */

static struct parameter_d *cmd_parm(struct dd_general_info *dgi,
                                    const char *name, short **data)
{
    char buf[16];
    int fn;

    g_strlcpy(buf, name, sizeof(buf));
    fn = dd_find_field(dgi, buf);
    if (fn < 0) g_error("field %s not found", name);
    *data = (short *)dgi->dds->qdat_ptrs[fn];
    return dgi->dds->parm[fn];
}

void edcmd_make_field(struct dd_general_info *dgi, const char *name,
                      float scale, float bias)
{
    char src[16] = "DBZ", dst[16];
    int fns, fnd;
    short *data;
    struct parameter_d *parm;

    g_strlcpy(dst, name, sizeof(dst));
    g_assert_cmpint(se_establish_field(dgi, src, dst, &fns, &fnd), >=, 0);
    parm = cmd_parm(dgi, name, &data);
    parm->parameter_scale = scale;
    parm->parameter_bias = bias;
    edcmd_fill(dgi, name, NAN);
}

void edcmd_set(struct dd_general_info *dgi, const char *name, int gate,
               double phys)
{
    short *data;
    struct parameter_d *parm = cmd_parm(dgi, name, &data);

    data[gate] = isnan(phys) ? (short)parm->bad_data
        : (short)lround(phys * parm->parameter_scale + parm->parameter_bias);
}

void edcmd_fill(struct dd_general_info *dgi, const char *name, double phys)
{
    int g, n = edcmd_ngates(dgi);
    for (g = 0; g < n; g++) edcmd_set(dgi, name, g, phys);
}

double edcmd_get(struct dd_general_info *dgi, const char *name, int gate)
{
    short *data;
    struct parameter_d *parm = cmd_parm(dgi, name, &data);

    if (data[gate] == (short)parm->bad_data) return NAN;
    return ((double)data[gate] - parm->parameter_bias)
        / parm->parameter_scale;
}

double edcmd_tol(struct dd_general_info *dgi, const char *name)
{
    short *data;
    return 0.51 / fabs(cmd_parm(dgi, name, &data)->parameter_scale);
}

int edcmd_expect(struct dd_general_info *dgi, const char *what,
                 const char *name, int gate, double want)
{
    double got = edcmd_get(dgi, name, gate);

    if (isnan(want) ? isnan(got)
        : (!isnan(got) && fabs(got - want) <= edcmd_tol(dgi, name)))
        return 0;
    g_printerr("FAIL: %s: %s gate %d is %g, expected %g\n",
               what, name, gate, got, want);
    return 1;
}

void edcmd_set_boundary(int g1, int g2)
{
    struct solo_edit_stuff *seds = return_sed_stuff();
    int g;

    memset(seds->boundary_mask_array, 0,
           seds->max_gates * sizeof(*seds->boundary_mask_array));
    for (g = g1; g <= g2; g++) seds->boundary_mask_array[g] = 1;
    seds->boundary_mask = seds->boundary_mask_array;
    seds->boundary_exists = seds->use_boundary = YES;
}
