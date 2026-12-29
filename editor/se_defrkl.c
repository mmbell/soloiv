/* 	$Id$	 */

#ifndef lint
static char vcid[] = "$Id$";
#endif /* lint */

# define NEW_ALLOC_SCHEME

# include <dorade_headers.h>
# include "solo_editor_structs.h"
# include <ui.h>
# include <ui_error.h>
# include <dd_math.h>
# include <s2_protos.h>
# include <soloedit_protos.h>
# include <soloiv_core_protos.h>
# include <glib.h>
# ifdef SOLOIV_IO_BACKEND_RADX
# include <radar_io.h>
# endif

extern GString *gs_complaints;

/*
 * 
 * 
 * se_defrekl
 * se_despeckle
 * se_flag_freckles
 *  
 */


/* c------------------------------------------------------------------------ */

int 
se_rescale_field (		/* #rescale-field# */
    int arg,
    struct ui_command *cmds
)	
{
    /* change the scale and bias a field is packed with; its physical
     * values stay the same
     */
    struct ui_command *cmdq=cmds+1; /* point to the first argument */
    struct solo_edit_stuff *seds;
    struct dd_general_info *dgi;
    struct dds_structs *dds;

    char *dst_name;
    float scale, bias, rcp_scale, x, old_scale, old_bias;
    double d;
    int ii, mark, reset_by_ray;
    int nc, fn, bad;
    short  *ss, *zz, *tt;


    dst_name = (cmdq++)->uc_text;
    scale = (cmdq++)->uc_v.us_v_float;
    bias = (cmdq++)->uc_v.us_v_float;

    seds = return_sed_stuff();
    if(seds->finish_up) {
	return(1);
    }
    seds->modified = YES;
    dgi = dd_window_dgi(seds->se_frame);
    nc = dgi->dds->celv->number_cells;
    /*
     * find the field to be thresholded
     */
    if((fn = dd_find_field(dgi, dst_name)) < 0) {
	/* field not found
	 */
	g_string_append_printf
	  (gs_complaints, "Field to be rescaled: %s not found\n", dst_name);
	seds->punt = YES;
	return(-1);
    }
    if(scale == 0) {
	g_string_append_printf
	  (gs_complaints, "Cannot rescale %s to a scale of 0\n", dst_name);
	seds->punt = YES;
	return(-1);
    }
    old_scale = dgi->dds->parm[fn]->parameter_scale;
    old_bias = dgi->dds->parm[fn]->parameter_bias;
    /*
     * The Radx reader starts every ray with the file's own scale and bias,
     * and a new field holds data in its current ones. Only the legacy
     * reader leaves the new scale over data still packed with the old.
     */
    reset_by_ray = fn >= dgi->source_num_parms;
# ifdef SOLOIV_IO_BACKEND_RADX
    if(rio_is_managed(dgi))
	  reset_by_ray = YES;
# endif
    if(!reset_by_ray) {
	if(dgi->new_sweep) {
	    /* nab and keep the old scale and bias */
	    seds->old_scale[fn] = old_scale;
	    seds->old_bias[fn] = old_bias;
	}
	old_scale = seds->old_scale[fn];
	old_bias = seds->old_bias[fn];
    }
    dgi->dds->parm[fn]->parameter_scale = scale;
    dgi->dds->parm[fn]->parameter_bias = bias;
    rcp_scale = 1./old_scale;

# ifdef NEW_ALLOC_SCHEME
    ss = (short *)dgi->dds->qdat_ptrs[fn];
# else
    ss = (short *)((char *)dgi->dds->rdat[fn] + sizeof(struct paramdata_d));
# endif
    zz = ss +nc;
    bad = dgi->dds->parm[fn]->bad_data;
    
    /*
     * loop through the data
     */

    for(; ss < zz; ss++) {
	if(*ss == bad)
	      continue;	
	x = DD_UNSCALE((float)(*ss), rcp_scale, old_bias);
	d = DD_SCALE(x, scale, bias);
	if(d < -32768. || d > 32767. || d == bad) {
	    /* it would wrap around to some other value */
	    g_string_append_printf
	      (gs_complaints, "%s: %g does not fit in 16 bits with a scale of"
	       " %g and a bias of %g\n", dst_name, x, scale, bias);
	    seds->punt = YES;
	    return(-1);
	}
	*ss = d;
    }
    return(fn);
}
/* c------------------------------------------------------------------------ */

int 
se_ring_zap (		/* #remove-ring# */
    int arg,
    struct ui_command *cmds
)	
{
    /* routine to remove a ring of data; e.g. a test pulse
     */
    struct ui_command *cmdq=cmds+1; /* point to the first argument */
    struct solo_edit_stuff *seds;
    struct dd_general_info *dgi;
    struct dds_structs *dds;

    char *dst_name;
    float rr, r1, r2=1.e22;
    int ii, mark, gg, g1, g2;
    int nc, nd, fn, bad, a_speckle;
    short  *ss, *zz, *tt;
    unsigned short *bnd;


    dst_name = (cmdq++)->uc_text;
    r1 = KM_TO_M((cmdq++)->uc_v.us_v_float); /* get it to meters */
    if(cmdq->uc_ctype == UTT_VALUE)
	  r2 = KM_TO_M((cmdq)->uc_v.us_v_float);

    seds = return_sed_stuff();
    if(seds->finish_up) {
	return(1);
    }
    seds->modified = YES;
    dgi = dd_window_dgi(seds->se_frame);
    nc = dgi->clip_gate+1;
    bnd = seds->boundary_mask;
    /*
     * find the field to be thresholded
     */
    if((fn = dd_find_field(dgi, dst_name)) < 0) {
	/* field not found
	 */
	g_string_append_printf
	  (gs_complaints, "Field to be de-ringed: %s not found\n", dst_name);
	seds->punt = YES;
	return(-1);
    }
# ifdef NEW_ALLOC_SCHEME
    ss = (short *)dgi->dds->qdat_ptrs[fn];
# else
    ss = (short *)((char *)dgi->dds->rdat[fn] + sizeof(struct paramdata_d));
# endif
    zz = ss +nc;
    bad = dgi->dds->parm[fn]->bad_data;
    /* dd_cell_num returns the nearest gate for a range off either end of the
     * ray, so a ring entirely off the ray must be dropped here
     */
    rr = .5 * (dgi->dds->celvc->dist_cells[1] - dgi->dds->celvc->dist_cells[0]);
    if(r1 > dgi->dds->celvc->dist_cells[nc-1] +rr ||
       r2 < dgi->dds->celvc->dist_cells[0] -rr)
	  return(fn);
    if(r2 > dgi->dds->celvc->dist_cells[nc-1])
	  r2 = dgi->dds->celvc->dist_cells[nc-1];
    g1 = dd_cell_num(dgi->dds, 0, r1);
    g2 = dd_cell_num(dgi->dds, 0, r2) +1;
    ss += g1;
    bnd += g1;
    
    /*
     * loop through the data
     */

    for(; g1++ < g2; ss++, bnd++) {
	if(!(*bnd))
	      continue;	
	*ss = bad;
    }
    return(fn);
}
/* c------------------------------------------------------------------------ */

int 
se_fix_vortex_vels ( /* #fix-vortex-velocities# */
    int arg,
    struct ui_command *cmds
)	
{
    /* routine to remove discountinuities (freckles) from the data
     * such as birds and radio towers by comparing a particular
     * data point to a running average that is ahead of the point of interest
     * but switches to a trailing average once enough good points
     * have been encountered
     */
    static double vConsts[16], *ctr, rcp_half_nyqL, d_round=.5;
    static int level_bias, levels;
    struct ui_command *cmdq=cmds+1; /* point to the first argument */
    int fn, fnd, ii, jj, kk, mm, mark, nc, idiff, bad, badL, badS;
    double d, vL, vS, wvl, freq, prfL, prfS, ratioXY;
    double av_nyqL, av_nyqS;
    char *name, *dst_name;
    char *vl="VL", *vs="VS";
    int fn_vl, fn_vs;
    float *fptr, *ipptr, X, Y, scale, bias;
    float rcp_scaleL, biasL, rcp_scaleS, biasS;

    struct solo_edit_stuff *seds;
    struct dd_general_info *dgi;
    struct dds_structs *dds;
    struct radar_d *radd;
    struct parameter_d *parm;

    short *ss, *zz, *vl_ptr, *vs_ptr, *dst;
    short *bnd;
    /*
     * boundary mask is set to 1 if the corresponding cell satisfies
     * conditions of the boundaries
     */
    seds = return_sed_stuff();	/* solo editing struct */
    if(seds->finish_up) {
	return(1);
    }
    seds->modified = YES;
    bnd = (short *) seds->boundary_mask;
    dgi = dd_window_dgi(seds->se_frame);
    dds = dgi->dds;
    radd = dds->radd;
    name = (cmdq++)->uc_text;
    nc = dgi->clip_gate +1;

    if((fn = dd_find_field(dgi, name)) < 0) {
	g_string_append_printf
	  (gs_complaints, "Vortex velocity field: %s not found\n", name);
	seds->punt = YES;
	return(-1);
    }
# ifdef NEW_ALLOC_SCHEME
    ss = (short *)dds->qdat_ptrs[fn];
# else
    ss = (short *)((char *)dds->rdat[fn] +sizeof(struct paramdata_d));
# endif
    zz = ss +nc;

    if((fn_vl = dd_find_field(dgi, vl)) < 0) {
	g_string_append_printf
	  (gs_complaints, "Vortex velocity field: %s not found\n", vl);
	seds->punt = YES;
	return(-1);
    }
# ifdef NEW_ALLOC_SCHEME
    vl_ptr = (short *)dds->qdat_ptrs[fn_vl];
# else
    vl_ptr = (short *)((char *)dds->rdat[fn_vl] +sizeof(struct paramdata_d));
# endif

    if((fn_vs = dd_find_field(dgi, vs)) < 0) {
	g_string_append_printf
	  (gs_complaints, "Vortex velocity field: %s not found\n", vs);
	seds->punt = YES;
	return(-1);
    }
# ifdef NEW_ALLOC_SCHEME
    vs_ptr = (short *)dds->qdat_ptrs[fn_vs];
# else
    vs_ptr = (short *)((char *)dds->rdat[fn_vs] +sizeof(struct paramdata_d));
# endif

    bad = dds->parm[fn]->bad_data;

    if(seds->process_ray_count == 1 || seds->sweep_ray_count == 1) {
	/*
	 * set up constants
	 * first calculate the average frequency
	 */
	parm = dds->parm[fn_vs];
	fptr = &radd->freq1;

	for(d=0, ii=0, kk=1; ii < 5; ii++, kk<<=1) {
	    if(kk & parm->xmitted_freq) {
		d += *(fptr +ii);
	    }
	}
	/* frequency is in Ghz */
	wvl = d > 0 && radd->num_freq_trans > 0 ?
	  SPEED_OF_LIGHT/((d/(double)(radd->num_freq_trans)) * 1.e9) : 0;
	/*
	 * get the PRFs
	 */
	for(ii=0, kk=1; ii < 5; ii++, kk<<=1) {
	    if(kk & parm->interpulse_time) {
		break;
	    }
	}
	/* prfS is the greater prf
	 * the interpulse period is in milliseconds
	 */
	ipptr = &radd->interpulse_per1;
	prfS = ii < 5 && *(ipptr + ii) > 0 ? 1./(*(ipptr + ii) *.001) : 0;
	parm = dds->parm[fn_vl];

	for(ii=0, kk=1; ii < 5; ii++, kk<<=1) {
	    if(kk & parm->interpulse_time) {
		break;
	    }
	}
	prfL = ii < 5 && *(ipptr + ii) > 0 ? 1./(*(ipptr + ii) *.001) : 0;

	/* not all readers supply the frequencies and interpulse periods */
	levels = 0;
	if(wvl > 0 && prfL > 0 && prfS > 1.05 * prfL) {
	    X = prfS/(prfS - prfL);
	    Y = prfL/(prfS - prfL);
	    ratioXY = prfS/prfL;
	    levels = (int)(X + Y + .1);
	}
	/* the constants below only hold for PRFs in the ratio 5 to 4 */
	if(levels != 9) {
	    g_string_append_printf
	      (gs_complaints, "fix-vortex-velocities needs the frequency and "
	       "two PRFs in the ratio 5 to 4;\n%s has wavelength %.4f m, "
	       "PRFs %.1f (VS) and %.1f (VL)\n"
	       , dgi->sweep_file_name, wvl, prfS, prfL);
	    seds->punt = YES;
	    return(-1);
	}
	level_bias = levels/2;
	av_nyqS = .25 * wvl * prfS;
	av_nyqL = .25 * wvl * prfL;
	rcp_half_nyqL = 1./(.5 * av_nyqL);
	ctr = &vConsts[level_bias];
	*ctr = 0;

	for(ii=1; ii <= level_bias; ii++) {
	    switch(ii) {
		/* these cases represent (vL - vS) normalized
		 * by half the nyquist velocity
		 */
	    case 1:		/*  */
		d = av_nyqL * (1. + ratioXY);
		*(ctr - ii) = d;
		*(ctr + ii) = -d;
		break;

	    case 2:
		d = 2. * av_nyqL * (1. + ratioXY);
		*(ctr - ii) = d;
		*(ctr + ii) = -d;
		break;

	    case 3:
		d = av_nyqL * (2. + ratioXY);
		*(ctr - ii) = -d;
		*(ctr + ii) = d;
		break;

	    case 4:
		d = av_nyqL;
		*(ctr - ii) = -d;
		*(ctr + ii) = d;
		break;
	    }
	}
	/* vS corresponds to V1 in some of the documentation
	 * and vL corresponds to V2
	 */
	d = -2. * av_nyqL;

	for(ii=0; ii < levels; ii++) {
	    printf("dual prt const: %6.2f for (vs-vl) = %8.4f\n"
		      , vConsts[ii], d);
	    d += .5 * av_nyqL;
	}
    }

    /* the three fields need not have the same scale and bias */
    scale = dds->parm[fn]->parameter_scale;
    bias = dds->parm[fn]->parameter_bias;
    badL = dds->parm[fn_vl]->bad_data;
    rcp_scaleL = 1./dds->parm[fn_vl]->parameter_scale;
    biasL = dds->parm[fn_vl]->parameter_bias;
    badS = dds->parm[fn_vs]->bad_data;
    rcp_scaleS = 1./dds->parm[fn_vs]->parameter_scale;
    biasS = dds->parm[fn_vs]->parameter_bias;

    for(; ss < zz; ss++,bnd++,vl_ptr++,vs_ptr++) {
	if(!(*bnd))
	      continue;
	if(*vs_ptr == badS || *vl_ptr == badL) {
	    *ss = bad;
	    continue;
	}
	vS = DD_UNSCALE((double)*vs_ptr, rcp_scaleS, biasS);
	vL = DD_UNSCALE((double)*vl_ptr, rcp_scaleL, biasL);
	d = floor((vS - vL) * rcp_half_nyqL + level_bias + d_round);
	if(d < 0 || d >= levels) { /* no true velocity gives this pair */
	    *ss = bad;
	    continue;
	}
	kk = d;
	d = DD_SCALE(.5 * (vS + vL) + vConsts[kk], scale, bias);
	*ss = d > 32767. || d < -32767. ? bad : d;
    }

    return(1);
}
/* c------------------------------------------------------------------------ */

int 
se_defrekl (	/* #do-defreckling# */
    int arg,
    struct ui_command *cmds
)	
{
    /* routine to remove discountinuities (freckles) from the data
     * such as birds and radio towers by comparing a particular
     * data point to a running average that is ahead of the point of interest
     * but switches to a trailing average once enough good points
     * have been encountered
     */
    struct ui_command *cmdq=cmds+1; /* point to the first argument */
    int fn, ii, jj, kk, mm, nn, mark, navg;
    int nc, ndx_ss, ndx_q0, q1_ndx, bad, out_of_bounds, scaled_thr;
    double rcp_ngts;
    char *name;

    struct solo_edit_stuff *seds;
    struct dd_general_info *dgi;
    struct dds_structs *dds;
    static struct running_avg_que *raq0, *raq1;
    struct que_val *qv0, *qv1;

    short *ss, xx, ref0, ref1;
    short *bnd;
    /* boundary mask is set to 1 if the corresponding cell satisfies
     * conditions of the boundaries
     */

    seds = return_sed_stuff();	/* solo editing struct */
    if(seds->finish_up) {
	return(1);
    }
    seds->modified = YES;
    bnd = (short *) seds->boundary_mask;
    dgi = dd_window_dgi(seds->se_frame);
    dds = dgi->dds;
    name = (cmdq++)->uc_text;
    mm = strlen(name);

    if((fn = dd_find_field(dgi, name)) < 0) {
	uii_printf("Field to be defreckled: %s not found\n", name);
	seds->punt = YES;
	return(-1);
    }
# ifdef NEW_ALLOC_SCHEME
    ss = (short *)dds->qdat_ptrs[fn];
# else
    ss = (short *)((char *)dds->rdat[fn] +sizeof(struct paramdata_d));
# endif
    scaled_thr = DD_SCALE(seds->freckle_threshold
		   , dds->parm[fn]->parameter_scale
		   , dds->parm[fn]->parameter_bias);
    bad = dds->parm[fn]->bad_data;
    navg = seds->freckle_avg_count;
    rcp_ngts = 1./navg;

    if(seds->process_ray_count == 1) {
	/*
	 * set up for two running average ques
	 */
	raq0 = se_return_ravgs(navg);
	raq1 = se_return_ravgs(navg);
    }
    nc = dgi->clip_gate +1;
    nn = navg +1;

    for(ndx_ss=0; ndx_ss < nc;) { /* move the cell index to the first
				   * good gate inside the next boundary */
	for(; ndx_ss < nc &&
	    (!(*(bnd+ndx_ss)) || *(ss+ndx_ss) == bad); ndx_ss++);
	/*
	 * see if we can set up a leading queue
	 */
	for(mm=0,jj=ndx_ss; mm < nn && jj < nc && *(bnd+jj); jj++) {
	    if(*(ss+jj) != bad) mm++;
	}
	if(mm < nn) {
	    ndx_ss = jj;
	    continue;		/* can't set up queue */
	}
	out_of_bounds = NO;
	/*
	 * initialize the leading average queue
	 */
	qv0 = raq0->at;
	qv1 = raq1->at;
	raq0->sum = raq1->sum = 0;

	for(ndx_q0=ndx_ss,mm=0;; ndx_q0++) {
	    if((xx = *(ss+ndx_q0)) != bad) {
		if(!mm++)
		      continue;	/* don't use the first good gate in the avg
				 */
		/* put this val in the first queue
		 */
		raq0->sum += xx;
		qv0->val = xx;
		qv0 = qv0->next;
		if(mm >= navg+1) {
		    break;
		}
	    }
	}
	ref0 = raq0->sum * rcp_ngts;
	/*
	 * now loop through the data until we have encountered
	 * navg good gates for the trailing average
	 */
	for(mm=0; ndx_q0 < nc; ndx_ss++) {
	    if((xx = *(ss+ndx_ss)) == bad)
		  continue;
	    if(abs((int)(xx -ref0)) > scaled_thr) {
		*(ss+ndx_ss) = bad;
	    }
	    else {		/* add this point to the trailing average */
		raq1->sum += xx;
		qv1->val = xx;
		qv1 = qv1->next;
		if(++mm >= navg) {
		    break;
		}
	    }
	    /* find the next good point for the leading average
	     */
	    for(ndx_q0++; ndx_q0 < nc; ndx_q0++) {
		if(!(*(bnd+ndx_q0))) { /* we've gone beyond the boundary */
		    out_of_bounds = YES;
		    break;
		}
		if((xx = *(ss+ndx_q0)) != bad) {
		    raq0->sum -= qv0->val;
		    raq0->sum += xx;
		    qv0->val = xx;
		    qv0 = qv0->next;
		    ref0 = raq0->sum * rcp_ngts;
		    break;
		}
	    }
	    if(out_of_bounds || ndx_q0 >= nc)
		  break;
	}
	if(out_of_bounds || ndx_q0 >= nc) {
	    ndx_ss = ndx_q0;
	    continue;
	}
	ref1 = raq1->sum * rcp_ngts;

	/*
	 * else shift to a trailing average
	 */

	for(ndx_ss++; ndx_ss < nc; ndx_ss++) {
	    if(!(*(bnd+ndx_ss)))
		break;		/* we've gone beyond the boundary
				 */
	    if((xx = *(ss+ndx_ss)) == bad)
		  continue;

	    if(abs((int)(xx -ref1)) > scaled_thr) {
		*(ss+ndx_ss) = bad;
	    }
	    else {		/* add this point to the trailing average */
		raq1->sum -= qv1->val;
		raq1->sum += xx;
		qv1->val = xx;
		qv1 = qv1->next;
		ref1 = raq1->sum * rcp_ngts;
	    }
	}
    }
    return(1);
}
/* c------------------------------------------------------------------------ */

int 
se_flag_freckles (	/* #flag-freckles# */
    int arg,
    struct ui_command *cmds
)	
{
    /* routine to remove discountinuities (freckles) from the data
     * such as birds and radio towers by comparing a particular
     * data point to a running average that is ahead of the point of interest
     * but switches to a trailing average once enough good points
     * have been encountered
     */
    struct ui_command *cmdq=cmds+1; /* point to the first argument */
    int fn, ii, jj, kk, mm, nn, mark, navg;
    int nc, ndx_ss, ndx_q0, q1_ndx, bad, out_of_bounds, scaled_thr;
    double rcp_ngts;
    char *name;

    struct solo_edit_stuff *seds;
    struct dd_general_info *dgi;
    struct dds_structs *dds;
    static struct running_avg_que *raq0, *raq1;
    struct que_val *qv0, *qv1;

    short *ss, xx, ref0, ref1;
    unsigned short *bnd, *flag;
    /* boundary mask is set to 1 if the corresponding cell satisfies
     * conditions of the boundaries
     */

    if(strncmp(cmds->uc_text, "flag-glitches", 7) == 0) {
       ii = se_flag_glitches(arg, cmds);
       return ii;
    }

    seds = return_sed_stuff();	/* solo editing struct */
    if(seds->finish_up) {
	return(1);
    }
    seds->modified = YES;
    bnd = seds->boundary_mask;
    seds->bad_flag_mask = flag = seds->bad_flag_mask_array;
    dgi = dd_window_dgi(seds->se_frame);
    dds = dgi->dds;
    name = (cmdq++)->uc_text;
    mm = strlen(name);

    if((fn = dd_find_field(dgi, name)) < 0) {
	g_string_append_printf
	  (gs_complaints, "Field to be defreckled: %s not found\n", name);
	seds->punt = YES;
	return(-1);
    }
# ifdef NEW_ALLOC_SCHEME
    ss = (short *)dds->qdat_ptrs[fn];
# else
    ss = (short *)((char *)dds->rdat[fn] +sizeof(struct paramdata_d));
# endif
    /* a difference, so the bias does not apply */
    scaled_thr = DD_SCALE(seds->freckle_threshold
		   , dds->parm[fn]->parameter_scale, 0);
    bad = dds->parm[fn]->bad_data;
    navg = seds->freckle_avg_count;
    if(navg < 1) {
	g_string_append_printf
	  (gs_complaints, "freckle-average must be at least 1 gate, not %d\n"
	   , navg);
	seds->punt = YES;
	return(-1);
    }
    rcp_ngts = 1./navg;

    if(seds->process_ray_count == 1) {
	/*
	 * set up for two running average queues
	 */
	raq0 = se_return_ravgs(navg);
	raq1 = se_return_ravgs(navg);
    }
    nc = dgi->clip_gate +1;
    nn = navg +1;

    for(ndx_ss=0; ndx_ss < nc;) { /* move the cell index to the first
				   * good gate inside the next boundary */
	for(; ndx_ss < nc && (!(*(bnd+ndx_ss)) || *(ss+ndx_ss) == bad);
	    ndx_ss++);
	/*
	 * see if we can set up a leading queue
	 */
	for(mm=0,jj=ndx_ss; mm < nn && jj < nc && *(bnd+jj); jj++) {
	    if(*(ss+jj) != bad) mm++;
	}
	if(mm < nn) {
	    ndx_ss = jj;
	    continue;		/* can't set up queue */
	}
	out_of_bounds = NO;
	/*
	 * initialize the leading average queue
	 */
	qv0 = raq0->at;
	raq0->sum = raq1->sum = 0;
	for(ndx_q0=ndx_ss,mm=0;; ndx_q0++) {
	    if((xx = *(ss+ndx_q0)) != bad) {
		if(!mm++)
		      continue;	/* don't use the first good gate in the avg
				 */
		/* put this val in the first queue
		 */
		raq0->sum += xx;
		qv0->val = xx;
		qv0 = qv0->next;
		if(mm >= navg+1) {
		    break;
		}
	    }
	}
	ref0 = raq0->sum * rcp_ngts;
	qv1 = raq1->at;
	/*
	 * now loop through the data until we have encountered
	 * navg good gates for the trailing average
	 */
	for(mm=0; ndx_q0 < nc; ndx_ss++) {
	    if((xx = *(ss+ndx_ss)) == bad)
		  continue;
	    if(abs((int)(xx -ref0)) > scaled_thr) {
		*(flag+ndx_ss) = 1; /* flag this gate */
	    }
	    else {		/* add this point to the trailing average */
		raq1->sum += xx;
		qv1->val = xx;
		qv1 = qv1->next;
		if(++mm >= navg) {
		    break;
		}
	    }
	    /* find the next good point for the leading average
	     */
	    for(ndx_q0++; ndx_q0 < nc; ndx_q0++) {
		if(!(*(bnd+ndx_q0))) { /* we've gone beyond the boundary */
		    out_of_bounds = YES;
		    break;
		}
		if((xx = *(ss+ndx_q0)) != bad) {
		    raq0->sum -= qv0->val;
		    raq0->sum += xx;
		    qv0->val = xx;
		    qv0 = qv0->next;
		    ref0 = raq0->sum * rcp_ngts;
		    break;
		}
	    }
	    if(out_of_bounds || ndx_q0 >= nc)
		  break;
	}
	if(out_of_bounds || ndx_q0 >= nc) {
	    ndx_ss = ndx_q0;
	    continue;
	}
	ref1 = raq1->sum * rcp_ngts;

	/*
	 * else shift to a trailing average
	 */

	for(ndx_ss++; ndx_ss < nc; ndx_ss++) {
	    if(!(*(bnd+ndx_ss)))
		break;		/* we've gone beyond the boundary
				 */
	    if((xx = *(ss+ndx_ss)) == bad)
		  continue;

	    if(abs((int)(xx -ref1)) > scaled_thr) {
		*(flag+ndx_ss) = 1; /* flag this gate */
	    }
	    else {		/* add this point to the trailing average */
		raq1->sum -= qv1->val;
		raq1->sum += xx;
		qv1->val = xx;
		qv1 = qv1->next;
		ref1 = raq1->sum * rcp_ngts;
	    }
	}
    }
    return(1);
}
/* c------------------------------------------------------------------------ */

int 
se_flag_glitches (	/* #flag-glitches# */
    int arg,
    struct ui_command *cmds
)	
{
    /* routine to remove discountinuities (freckles) from the data
     * such as birds and radio towers by comparing a particular
     * data point to a running average that is ahead of the point of interest
     * but switches to a trailing average once enough good points
     * have been encountered
     */
    struct ui_command *cmdq=cmds+1; /* point to the first argument */
    int fn, ii, jj, kk, mm, nn, mark, navg;
    int nc, ndx_ss, bad, scaled_thr;
    int ndx_qend, ndx_qctr, min_bins, good_bins, half, sum, ival;
    double rcp_ngts, davg, diff;
    char *name;
    static int que_size = 0;
    static int *que, *qctr;

    struct solo_edit_stuff *seds;
    struct dd_general_info *dgi;
    struct dds_structs *dds;

    short *ss;
    unsigned short *bnd, *flag;
    /* boundary mask is set to 1 if the corresponding cell satisfies
     * conditions of the boundaries
     */

    seds = return_sed_stuff();	/* solo editing struct */
    if(seds->finish_up) {
	return(1);
    }
    seds->modified = YES;
    bnd = seds->boundary_mask;
    seds->bad_flag_mask = flag = seds->bad_flag_mask_array;
    dgi = dd_window_dgi(seds->se_frame);
    dds = dgi->dds;
    name = (cmdq++)->uc_text;
    mm = strlen(name);

    if((fn = dd_find_field(dgi, name)) < 0) {
	g_string_append_printf
	  (gs_complaints, "Field to be deglitched: %s not found\n", name);
	seds->punt = YES;
	return(-1);
    }
# ifdef NEW_ALLOC_SCHEME
    ss = (short *)dds->qdat_ptrs[fn];
# else
    ss = (short *)((char *)dds->rdat[fn] +sizeof(struct paramdata_d));
# endif
    /* a difference, so the bias does not apply */
    scaled_thr = DD_SCALE(seds->deglitch_threshold
		   , dds->parm[fn]->parameter_scale, 0);
    bad = dds->parm[fn]->bad_data;
    /* the defaults must not be written back into seds: the settings are kept
     * for later passes, where the radius (and so the default minimum) may be
     * different
     */
    navg = (seds->deglitch_radius < 1 ? 3 : seds->deglitch_radius) *2 +1;
    half = navg/2;

    min_bins = seds->deglitch_min_bins;
    if( min_bins < 1 || min_bins > navg )
      { min_bins = navg; }

    /*
     * The ring holds exactly navg values and is indexed modulo navg; que_size
     * is only the allocated capacity (it never shrinks), so a smaller radius
     * after a larger one must not index the ring modulo the capacity.
     */
    if( navg > que_size ) {
       if( que_size )
	 { free( que ); }
       que = (int *)malloc( navg * sizeof( int ));
       que_size = navg;
    }
    nc = dgi->clip_gate +1;

    for( ndx_ss = 0; ndx_ss < nc; ) {
       /*
	* move the cell index to the first
	* gate inside the next boundary
	*/
	for(; ndx_ss < nc && !(*(bnd + ndx_ss)); ndx_ss++ );
	/*
	 * set up the queue
	 */
	ndx_qend = 0;
	good_bins = 0;
	sum = 0;

	/* and start looking for the good gates count to equal or
	 * exceed the min_bins and the center bin not be bad
	 */

	for(mm = 0; ndx_ss < nc && *(bnd+ndx_ss); ndx_ss++ ) {
	   if( ++mm > navg ) {	/* after the que is full */
	      ival = *(que + ndx_qend);
	      if( ival != bad )
		{ good_bins--; sum -= ival; }
	   }
	   ival = *(ss + ndx_ss); /* raw data value */
	   *(que + ndx_qend) = ival;
	   if( ival != bad )
	     { sum += ival; good_bins++; }
	   else
	     { mark = 0; }

	   ndx_qctr = (ndx_qend - half + navg ) % navg;
	   qctr = que + ndx_qctr;

	   if( mm > half && good_bins >= min_bins && *qctr != bad ) {
	      /* (the centre gate has been read: mm > half) */
	      /*
	       * do a test
	       */
	      davg = (double)(sum - *qctr)/(double)(good_bins -1);
	      if(( diff = FABS( davg - *qctr)) > scaled_thr ) {
		 sum -= *qctr;
		 good_bins--;
		 *qctr = bad;
		 ii = ndx_ss - half;
		 *(flag + ndx_ss - half) = 1; /* flag this gate */
	      }
	   }
	   ndx_qend = (ndx_qend +1) % navg;
	}
    }
    return(1);
}
/* c------------------------------------------------------------------------ */

int 
se_despeckle (		/* #despeckle# */
    int arg,
    struct ui_command *cmds
)	
{
    int below;
    struct ui_command *cmdq=cmds+1; /* point to the first argument */
    struct solo_edit_stuff *seds;
    struct dd_general_info *dgi;
    struct dds_structs *dds;
    char *dst_name;

    int nc, nd, fn, bad, a_speckle;
    int ii, nn, mark;
    short  *ss, *zz, *tt;
    unsigned short *bnd;


    dst_name = (cmdq++)->uc_text;
    nd = strlen(dst_name);

    seds = return_sed_stuff();
    if(seds->finish_up) {
	return(1);
    }
    seds->modified = YES;
    a_speckle = seds->a_speckle;
    dgi = dd_window_dgi(seds->se_frame);
    dds = dgi->dds;
    nc = dgi->clip_gate+1;
    bnd = seds->boundary_mask;
    /*
     * find the field to be thresholded
     */
    if((fn = dd_find_field(dgi, dst_name)) < 0) {
	/* field not found
	 */
	g_string_append_printf
	  (gs_complaints, "Field to be despeckled: %s not found\n", dst_name);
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

    for(; ss < zz;) {
	if(*ss == bad) {
	    ss++; bnd++;
	    continue;
	}
	/* find the length of this run of good gates. This does not depend on
	 * the boundary: a piece cut off a long run by the edge of the
	 * boundary is not a speckle
	 */
	for(tt=ss,nn=0; ss < zz && *ss != bad; nn++,ss++,bnd++);
	if(nn > a_speckle)
	      continue;		/* not a speckle */
	for(; tt < ss; tt++) {	/* zap speckle inside the boundary */
	    if(*(bnd -(ss-tt)))
		  *tt = bad;
	}
    }
    return(fn);
}  
/* c------------------------------------------------------------------------ */

/* c------------------------------------------------------------------------ */

/* c------------------------------------------------------------------------ */



