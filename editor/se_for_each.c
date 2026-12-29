/* 	$Id$	 */

#ifndef lint
static char vcid[] = "$Id$";
#endif /* lint */

# define NEW_ALLOC_SCHEME

# include "dorade_headers.h"
# include "input_sweepfiles.h"
# include "solo_editor_structs.h"
# include "dd_files.h"
# include <seds.h>
# include <ui.h>
# include <ui_error.h>
# include <s2_protos.h>
# include <soloedit_protos.h>
# include <soloiv_core_protos.h>
# include <dd_math.h>
# include <glib.h>
# ifdef SOLOIV_IO_BACKEND_RADX
# include <radar_io.h>
# endif

extern GString *gs_complaints;

/*
 * se_cpy_field
 * se_dir
 * se_establish_field
 * se_funfold
 * se_hard_zap
 * se_once_only
 * se_readin_cmds
 * se_threshold_field
 *  
 *  
 *  
 */


/* c------------------------------------------------------------------------ */

int 
se_for_each_ray (		/* #for-each-ray# */
    int arg,
    struct ui_command *cmds
)	
{
    int mark=0;
    return(1);
}
/* c------------------------------------------------------------------------ */

/* the names header-value knows */
enum { HV_RANGE0, HV_SPACING, HV_NYQUIST, HV_FIXED, HV_SCAN_MODE, HV_IPP1
	 , HV_IPP2, HV_TILT, HV_ROTATION, HV_ELEVATION, HV_DIDDLE_EL
	 , HV_CORR_EL, HV_CORR_AZ, HV_CORR_ROT, HV_LAT, HV_LON, HV_ALT
	 , HV_AGL, HV_MSL_INTO_AGL, HV_COUNT };

static const char *hv_names[HV_COUNT] = {
    "range-to-first-cell", "cell-spacing", "nyquist-velocity"
      , "fixed-angle", "scan-mode", "ipp1", "ipp2", "tilt-angle"
      , "rotation-angle", "elevation-angle", "diddle-elevation"
      , "corr-elevation", "corr-azimuth", "corr-rot-angle", "latitude"
      , "longitude", "altitude", "agl-altitude", "msl-into-agl-corr"
};
/* c------------------------------------------------------------------------ */

static int se_header_name(const char *name)
{
    /* The full name, or else a unique beginning of one, or else a unique
     * part of one. Returns -1 for an unknown name, -2 for an ambiguous one
     */
    const char *aa;
    int ii, pass, count, hit=-1;

    for(ii=0; ii < HV_COUNT; ii++) {
	if(strcmp(hv_names[ii], name) == 0)
	      return(ii);
    }
    for(pass=0; pass < 2; pass++) {
	for(count=ii=0; ii < HV_COUNT; ii++) {
	    aa = strstr(hv_names[ii], name);
	    if(aa && (pass > 0 || aa == hv_names[ii])) {
		hit = ii;
		count++;
	    }
	}
	if(count)
	      return(count == 1 ? hit : -2);
    }
    return(-1);
}
/* c------------------------------------------------------------------------ */

static void se_note_header_edit(struct dd_general_info *dgi, int which)
{
    /* tell the writer which value to put in the file */
# ifdef SOLOIV_IO_BACKEND_RADX
    static const int what[HV_COUNT] = {
	RIO_HDR_RANGE0, RIO_HDR_SPACING, RIO_HDR_NYQUIST
	  , RIO_HDR_FIXED, RIO_HDR_SCAN_MODE, RIO_HDR_IPP1, RIO_HDR_IPP2
	  , RIO_HDR_TILT, RIO_HDR_ROTATION, RIO_HDR_ELEVATION
	  , RIO_HDR_ELEVATION, RIO_HDR_ELEVATION, RIO_HDR_AZIMUTH
	  , RIO_HDR_ROTATION, RIO_HDR_LAT, RIO_HDR_LON, RIO_HDR_ALT
	  , RIO_HDR_AGL, RIO_HDR_AGL
    };
    rio_mark_header_edit(dgi, what[which]);
# endif
}
/* c------------------------------------------------------------------------ */

int 
se_header_value (	/* #header-value# */
    int arg,
    struct ui_command *cmds
)	
{
    struct ui_command *cmdq=cmds+1; /* point to the first argument */
    struct solo_edit_stuff *seds;
    struct dd_general_info *dgi;
    struct dds_structs *dds;
    char *name, *s_val, extra;
    float f_val=0, *fptr, *cfptr, r0, spacing;
    double d;
    int ii, nn, which;

    name = (cmdq++)->uc_text;
    s_val = (cmdq)->uc_text;
    cmdq++;

    seds = return_sed_stuff();
    if(seds->finish_up) {
	return(1);
    }
    if((which = se_header_name(name)) < 0) {
	g_string_append_printf
	  (gs_complaints, "header-value: \"%s\" %s\n", name
	   , which == -2 ? "could be more than one header value"
	   : "is not a header value");
	seds->punt = YES;
	return(-1);
    }
    ii = -1;
    if(which == HV_SCAN_MODE) {	/* a name, or its number in the header */
	ii = dd_get_scan_mode( s_val );
	if(ii < 0 && sscanf(s_val, "%d%c", &ii, &extra) != 1)
	      ii = -1;
	if(ii >= MAX_MODES)
	      ii = -1;
    }
    else if(sscanf(s_val, "%f", &f_val) == 1 && isfinite(f_val) &&
	    !((which == HV_SPACING || which == HV_IPP1 || which == HV_IPP2 ||
	       which == HV_NYQUIST) && f_val <= 0)) {
	ii = 0;
    }
    if(ii < 0) {
	g_string_append_printf
	  (gs_complaints, "header-value: \"%s\" is not a valid %s\n"
	   , s_val, hv_names[which]);
	seds->punt = YES;
	return(-1);
    }
    seds->modified = YES;
    dgi = dd_window_dgi(seds->se_frame);
    dds = dgi->dds;

    if(dgi->new_sweep) {
      nn = dds->celv->number_cells;
      fptr = dds->celv->dist_cells;
      cfptr = dds->celvc->dist_cells;
      r0 = fptr[0];
      
      switch(which) {
      case HV_RANGE0:
	for(ii=0; ii < nn; ii++) {
	  fptr[ii] = f_val + (fptr[ii] - r0);
	  cfptr[ii] = fptr[ii] + dds->cfac->range_delay_corr;
	}
	dd_set_uniform_cells(dgi->dds);
	break;
      case HV_SPACING:
	spacing = f_val;
	for(ii=0; ii < nn; ii++) {
	  fptr[ii] = r0 + (double)ii * spacing;
	  cfptr[ii] = fptr[ii] + dds->cfac->range_delay_corr;
	}
	dd_set_uniform_cells(dgi->dds);
	break;
      case HV_NYQUIST:
	dds->radd->eff_unamb_vel = f_val;
	break;
      case HV_FIXED:
	dds->swib->fixed_angle = f_val;
	break;
      case HV_LAT:
	dds->radd->radar_latitude = f_val;
	break;
      case HV_LON:
	dds->radd->radar_longitude = f_val;
	break;
      case HV_ALT:
	dds->radd->radar_altitude = f_val;
	break;
      case HV_SCAN_MODE:
	dds->radd->scan_mode = ii;
	break;
      case HV_IPP1:
	dds->radd->interpulse_per1 = f_val;
	break;
      case HV_IPP2:
	dds->radd->interpulse_per2 = f_val;
	break;
      default:
	break;
      }
    }

    switch(which) {
    case HV_TILT:
       dds->asib->tilt = f_val;
       break;
    case HV_ROTATION:
       dds->asib->rotation_angle = f_val;
       break;
    case HV_ELEVATION:
       dds->ryib->elevation = f_val;
       break;
    case HV_DIDDLE_EL:
       d = 180. - dds->ryib->elevation;
       dds->ryib->elevation = FMOD360( d );
       break;
    case HV_CORR_EL:
       d = dds->ryib->elevation + f_val;
       dds->ryib->elevation = FMOD360( d );
       break;
    case HV_CORR_AZ:
       d = dds->ryib->azimuth + f_val;
       dds->ryib->azimuth = FMOD360( d );
       break;
    case HV_CORR_ROT:
	/* this change made after 2.2 released */
       if(dds->asib->rotation_angle <= -9990.) { /* the file has none */
	   g_string_append_printf
	     (gs_complaints, "header-value corr-rot-angle: this sweep has no"
	      " rotation angle to correct\n");
	   seds->punt = YES;
	   return(-1);
       }
       d = dds->asib->rotation_angle + f_val;
       dds->asib->rotation_angle = FMOD360( d );
       break;
    case HV_LAT:
       dds->asib->latitude = f_val;
       break;
    case HV_LON:
       dds->asib->longitude = f_val;
       break;
    case HV_ALT:
       dds->asib->altitude_msl = f_val;
       break;
    case HV_AGL:
       dds->asib->altitude_agl = f_val;
       break;
    case HV_MSL_INTO_AGL:
       dds->asib->altitude_agl = dds->asib->altitude_msl
	 +dds->cfac->pressure_alt_corr +f_val;
       break;
    default:
       break;
    }
    se_note_header_edit(dgi, which);

    return(1);
}  
/* c------------------------------------------------------------------------ */

int 
se_rewrite (	/* #rewrite# */
    int arg,
    struct ui_command *cmds
)	
{
  /* trigger a rewrite of this ray even though no other editing 
   * is taking place
   */

    struct solo_edit_stuff *seds;

    seds = return_sed_stuff();
    if(seds->finish_up) {
	return(1);
    }
    seds->modified = YES;
    return(1);
}
/* c------------------------------------------------------------------------ */

int 
se_remove_field (	/* #ignore-field# */
    int arg,
    struct ui_command *cmds
)	
{
    struct ui_command *cmdq=cmds+1; /* point to the first argument */
    struct dd_general_info *dgi;
    struct solo_edit_stuff *seds;
    char *name;
    int fn;

    seds = return_sed_stuff();
    if(seds->finish_up) {
	return(1);
    }
    name = (cmdq++)->uc_text;
    dgi = dd_window_dgi(seds->se_frame);

    if((fn = dd_find_field(dgi, name)) >= 0) {
	dgi->dds->field_present[fn] = NO;
	seds->modified = YES;
    }
    return(1);
}
/* c------------------------------------------------------------------------ */

static short se_to_field(double val, struct parameter_d *parm)
{
    /* pack a physical value; what does not fit in 16 bits becomes bad */
    double d = DD_SCALE(val, parm->parameter_scale, parm->parameter_bias);

    if(!(d >= -32768. && d <= 32767.))
	  return(parm->bad_data);
    return((short)d);
}
/* c------------------------------------------------------------------------ */

static short se_copy_gate(short val, struct parameter_d *src
			  , struct parameter_d *dst)
{
    /* one gate of field "src" as packed in field "dst" */
    if(val == src->bad_data)	/* each field has its own flag */
	  return(dst->bad_data);
    if(src->parameter_scale == dst->parameter_scale &&
       src->parameter_bias == dst->parameter_bias)
	  return(val);
    return(se_to_field(((double)val - src->parameter_bias)
		       / src->parameter_scale, dst));
}
/* c------------------------------------------------------------------------ */

int se_cpy_field(int arg, struct ui_command *cmds)	
{
    /*
     * #duplicate#
     * #establish-and-reset#
     * #copy#
     * #flagged-copy#
     * #shift-field#
     */
    struct ui_command *cmdq=cmds+1; /* point to the first argument */
    struct solo_edit_stuff *seds;
    struct dd_general_info *dgi;
    char *src_name, *dst_name;
    struct dds_structs *dds;
    struct parameter_d *sparm, *dparm;
    int ii, nn, fns, fnd, nc, bad;
    int fshift, inc;
    unsigned short *bnd, *flag;
    short *ss, *tt, *zz;

    src_name = (cmdq++)->uc_text;
    dst_name = (cmdq++)->uc_text;

    seds = return_sed_stuff();
    if(seds->finish_up) {
	return(1);
    }
    seds->modified = YES;
    dgi = dd_window_dgi(seds->se_frame);
    dds = dgi->dds;
    nc = dds->celv->number_cells;
    bnd = seds->boundary_mask;

    if((ii=se_establish_field(dgi, src_name, dst_name, &fns, &fnd)) < 0) {
	seds->punt = YES;
	return(ii);
    }
    sparm = dds->parm[fns];
    dparm = dds->parm[fnd];
# ifdef NEW_ALLOC_SCHEME
    ss = (short *)dds->qdat_ptrs[fns];
    tt = (short *)dds->qdat_ptrs[fnd];
# else
    ss = (short *)((char *)dds->rdat[fns] + sizeof(struct paramdata_d));
    tt = (short *)((char *)dds->rdat[fnd] + sizeof(struct paramdata_d));
# endif
    bad = dparm->bad_data;
    zz = ss +nc;

    /*
     * here's where we finally do the copying
     */
    if(strncmp(cmds->uc_text, "duplicate", 3) == 0) {
      for(; ss < zz; ss++,tt++) { /* dont use boundary */
	*tt = se_copy_gate(*ss, sparm, dparm);
      }
    }

    else if(strncmp(cmds->uc_text, "shift-field", 4) == 0) {
	fshift = seds->gates_of_shift;
	if(fshift > nc)		/* everything shifted out */
	      fshift = nc;
	if(fshift < -nc)
	      fshift = -nc;
	
	ii = fshift > 0 ? nc -1 : 0;
	inc = fshift > 0 ? -1 : 1;
	nn = fshift > 0 ? nc - fshift : nc + fshift;

	for( ; nn-- ; ii += inc ) {
	    *( tt + ii ) = se_copy_gate(*( ss + ii - fshift ), sparm, dparm);
	}
	/* fill in at whichever end
	 */
	ii = fshift < 0 ? nc -1 : 0;
	inc = fshift < 0 ? -1 : 1;
	nn = fshift < 0 ? -fshift : fshift;

	for( ; nn-- ; ii += inc ) {
	    *( tt + ii ) = bad;
	}
    }
    
    else if(strncmp(cmds->uc_text, "establish-and-reset", 3) == 0) {
	zz = tt +nc;
	for(; tt < zz; *tt++ = bad); /* just fill with bad flags */
    }

    else {			/* these two use the boundary */
      /* the masks are only set up to the clip gate, and with no boundary
       * are only as long as max_gates
       */
      if((seds->boundary_exists || nc > seds->max_gates) &&
	 nc > dgi->clip_gate+1)
	{ zz = ss + dgi->clip_gate+1; }

      if(strncmp(cmds->uc_text, "flagged-copy", 3) == 0) {
	/* copy using flags and boundary */
	seds->bad_flag_mask = flag = seds->bad_flag_mask_array;
      
	for(; ss < zz; ss++,tt++,bnd++,flag++) {
	  if(*bnd && *flag) {	/* copies everything including missing data */
	    *tt = se_copy_gate(*ss, sparm, dparm);
	  }
	}
      }
      else {			/* copy using boundary */
	for(; ss < zz; ss++,tt++,bnd++) {
	  if(*bnd) {
	    *tt = se_copy_gate(*ss, sparm, dparm);
	  }
	}
      }
    }
    return(1);
}  
/* c------------------------------------------------------------------------ */

int se_funfold(int arg, struct ui_command *cmds) /* #forced-unfolding# */
{
    struct ui_command *cmdq=cmds+1; /* point to the first argument */
    struct solo_edit_stuff *seds;
    struct dd_general_info *dgi;
    struct dds_structs *dds;
    struct parameter_d *parm;
    char *name;
    float ctr, nyqv;
    double val, diff;

    int nc, bad, fn;
    short *ss, *zz;
    unsigned short *bnd;

    name = (cmdq++)->uc_text;
    ctr = (cmdq++)->uc_v.us_v_float;

    seds = return_sed_stuff();
    if(seds->finish_up) {
	return(1);
    }
    seds->modified = YES;
    dgi = dd_window_dgi(seds->se_frame);
    dds = dgi->dds;
    nc = dgi->clip_gate+1;
    bnd = seds->boundary_mask;
    /*
     * find the field to be unfolded
     */
    if((fn = dd_find_field(dgi, name)) < 0) {
	/* field not found
	 */
	g_string_append_printf
	  (gs_complaints, "Field to be unfolded: %s not found\n", name);
	seds->punt = YES;
	return(-1);
    }
# ifdef NEW_ALLOC_SCHEME
    ss = (short *)dds->qdat_ptrs[fn];
# else
    ss = (short *)((char *)dds->rdat[fn] + sizeof(struct paramdata_d));
# endif
    zz = ss +nc;
    parm = dds->parm[fn];
    bad = parm->bad_data;
    nyqv = seds->nyquist_velocity ? seds->nyquist_velocity
	  : dds->radd->eff_unamb_vel;
    if(nyqv <=0)
	  return(-1);

    if(seds->process_ray_count == 1) {
	printf("Nyquist vel: %.1f\n", nyqv);
    }

    /*
     * loop through the data
     */

    for(; ss < zz; ss++,bnd++) {
	if(!(*bnd) || *ss == bad)
	      continue;

	val = ((double)*ss - parm->parameter_bias)/parm->parameter_scale;
	diff = ctr - val;
	/* half a count of slack: the data are only that good */
	if(fabs(diff) > nyqv + .5/fabs(parm->parameter_scale)) {
	    val += floor(diff/(2.*nyqv) + .5) * 2.*nyqv;
	    *ss = se_to_field(val, parm);
	}
    }
    return(fn);
}  
/* c------------------------------------------------------------------------ */

int se_hard_zap(int arg, struct ui_command *cmds) /* #unconditional-delete# */
{
    int below;			
    struct ui_command *cmdq=cmds+1; /* point to the first argument */
    struct solo_edit_stuff *seds;
    struct dd_general_info *dgi;
    struct dds_structs *dds;
    char *dst_name;

    int nc, nd, fn, bad;
    int ii, nn, mark;
    short  *ss, *zz;
    unsigned short *bnd;


    dst_name = (cmdq++)->uc_text;
    nd = strlen(dst_name);

    seds = return_sed_stuff();
    if(!seds->boundary_exists) {
	return(1);
    }
    if(seds->finish_up) {
	return(1);
    }
    seds->modified = YES;
    dgi = dd_window_dgi(seds->se_frame); dds = dgi->dds;
    nc = dgi->clip_gate+1;
    bnd = seds->boundary_mask;
    /*
     * find the field to be thresholded
     */
    if((fn = dd_find_field(dgi, dst_name)) < 0) {	
	/* field not found
	 */
      g_string_append_printf
	(gs_complaints, "Field to be deleted: %s not found\n", dst_name);
	seds->punt = YES;
	return(-1);
    }
# ifdef NEW_ALLOC_SCHEME
    ss = (short *)dds->qdat_ptrs[fn];
# else
    ss = (short *)((char *)dds->rdat[fn] + sizeof(struct paramdata_d));
# endif
    zz = ss +nc;
    bad = dds->parm[fn]->bad_data;

    /*
     * loop through the data
     */

    for(; ss < zz; ss++,bnd++) {
	if(*bnd)
	      *ss = bad;
    }
    return(fn);
}  
/* c------------------------------------------------------------------------ */

int se_threshold_field(int arg, struct ui_command *cmds) /* #threshold# */
{
    int below;
    struct ui_command *cmdq=cmds+1; /* point to the first argument */
    struct solo_edit_stuff *seds;
    struct dd_general_info *dgi;
    struct dds_structs *dds;
    char *thr_name, *dst_name, *where;
    float what, what2=0;

    int nc, nd, nchar, bad, thr_bad, fn, fgg;
    int gg, ii, jj, kk, nn, scaled_thr1, mark, fthr, scaled_thr2;
    short *anchor, *ss, *zz, *thr=NULL;
    unsigned short *bnd;


    dst_name = (cmdq++)->uc_text;
    thr_name = (cmdq++)->uc_text;
    where =    (cmdq++)->uc_text;
    what = (cmdq++)->uc_v.us_v_float;
    if(cmdq->uc_ctype == UTT_VALUE)
	  what2 = (cmdq)->uc_v.us_v_float;
    below = strstr(where, "below") ? YES : NO;
    nd = strlen(dst_name);
    nchar = strlen(thr_name);

    seds = return_sed_stuff();
    if(seds->finish_up) {
	return(1);
    }
    seds->modified = YES;
    dgi = dd_window_dgi(seds->se_frame);
    dds = dgi->dds;
    nc = dgi->clip_gate+1;
    fgg = seds->first_good_gate;
    bnd = seds->boundary_mask;
    /*
     * find the thr field
     */
    if((fthr = dd_find_field(dgi, thr_name)) < 0) {	
	/* thr field not found
	 */
	g_string_append_printf
	  (gs_complaints, "Threshold field: %s not found\n", thr_name);
	seds->punt = YES;
	return(-1);
    }
# ifdef NEW_ALLOC_SCHEME
    thr = (short *)dds->qdat_ptrs[fthr];
# else
    thr = (short *)((char *)dds->rdat[fthr] + sizeof(struct paramdata_d));
# endif
    thr_bad = dds->parm[fthr]->bad_data;
    /*
     * find the field to be thresholded
     */
    if((fn = dd_find_field(dgi, dst_name)) < 0) {	
	/* field not found
	 */
	g_string_append_printf
	  (gs_complaints, "Field to be thresholded: %s not found\n", dst_name);
	seds->punt = YES;
	return(-1);
    }
    strncpy(dgi->dds->parm[fn]->threshold_field, "          ", 8);
    strncpy(dgi->dds->parm[fn]->threshold_field, thr_name, nchar);
# ifdef NEW_ALLOC_SCHEME
    ss = (short *)dds->qdat_ptrs[fn];
# else
    ss = (short *)((char *)dds->rdat[fn] + sizeof(struct paramdata_d));
# endif
    zz = ss +nc;
    dgi->dds->parm[fn]->threshold_value = what;
    scaled_thr1 = DD_SCALE(what, dds->parm[fthr]->parameter_scale
			  , dds->parm[fthr]->parameter_bias);
    if(cmdq->uc_ctype == UTT_VALUE)
	  scaled_thr2 = DD_SCALE(what2, dds->parm[fthr]->parameter_scale
				 , dds->parm[fthr]->parameter_bias);
    bad = dds->parm[fn]->bad_data;

    /*
     * loop through the data
     */
    for(gg=0;  gg < fgg && ss < zz;  *ss = bad, gg++,ss++,thr++,bnd++);

    if(strncmp(where, "below", 3) == 0) {
	for(; ss < zz; ss++,thr++,bnd++) {
	    if(!(*bnd) || *ss == bad)
		  continue;
	    if(*thr == thr_bad || *thr < scaled_thr1) {
		*ss = bad;
	    }
	}
    }
    else if(strncmp(where, "above", 2) == 0) {
	for(; ss < zz; ss++,thr++,bnd++) {
	    if(!(*bnd) || *ss == bad)
		  continue;
	    if(*thr == thr_bad || *thr > scaled_thr1) {
		*ss = bad;
	    }
	}
    }
    else {			/* between */
	if(cmdq->uc_ctype == UTT_VALUE) {
	    for(; ss < zz; ss++,thr++,bnd++) {
		if(!(*bnd) || *ss == bad)
		      continue;
		if(*thr == thr_bad ||
		   (*thr >= scaled_thr1 && *thr <= scaled_thr2)) {
		    *ss = bad;
		}
	    }
	}
    }

    return(fn);
}  
/* c------------------------------------------------------------------------ */

int se_radial_shear(int arg, struct ui_command *cmds) /* #radial-shear# */
{
    struct ui_command *cmdq=cmds+1; /* point to the first argument */
    struct solo_edit_stuff *seds;
    struct dd_general_info *dgi;
    char *src_name, *dst_name;
    struct dds_structs *dds;
    int ii, gg, fns, fnd, nc, bad, inc, offset;
    unsigned short *bnd;
    short *ss, *tt;

    src_name = (cmdq++)->uc_text;
    dst_name = (cmdq++)->uc_text;

    seds = return_sed_stuff();
    if(seds->finish_up) {
	return(1);
    }
    seds->modified = YES;
    dgi = dd_window_dgi(seds->se_frame); dds = dgi->dds;
    bnd = seds->boundary_mask;

    if((ii=se_establish_field(dgi, src_name, dst_name, &fns, &fnd)) < 0) {
	seds->punt = YES;
	return(ii);
    }
# ifdef NEW_ALLOC_SCHEME
    ss = (short *)dds->qdat_ptrs[fns];
    tt = (short *)dds->qdat_ptrs[fnd];
# else
    ss = (short *)((char *)dds->rdat[fns] + sizeof(struct paramdata_d));
    tt = (short *)((char *)dds->rdat[fnd] + sizeof(struct paramdata_d));
# endif

    offset = seds->gate_diff_interval;
    nc = dgi->clip_gate+1;
    bad = dds->parm[fns]->bad_data;

    /*
     * loop through the data: shear = val[i+n] - val[i] in physical units.
     * Go away from gate i+n in case the field is replaced in place.
     */
    gg = offset < 0 ? nc-1 : 0;
    inc = offset < 0 ? -1 : 1;

    for(ii=0; ii < nc; ii++, gg += inc) {
	if(!bnd[gg])
	      continue;
	/*
	 * see if we can calculate a shear
	 */
	if((offset > 0 && gg >= nc-offset) || (offset < 0 && gg < -offset) ||
	   ss[gg] == bad || ss[gg+offset] == bad) {
	    tt[gg] = dds->parm[fnd]->bad_data;
	}
	else {
	    tt[gg] = se_to_field(((double)ss[gg+offset] - ss[gg])
				 / dds->parm[fns]->parameter_scale
				 , dds->parm[fnd]);
	}
    }
    return(fnd);
}  
/* c------------------------------------------------------------------------ */

