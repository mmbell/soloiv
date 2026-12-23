/* 	$Id$	 */

#ifndef lint
static char vcid[] = "$Id$";
#endif /* lint */

# define NEW_ALLOC_SCHEME

/*
 * 
 * se_histo_fin_irreg_areas
 * se_histo_fin_irreg_counts
 * se_histo_fin_areas
 * se_histo_fin_counts
 * 
 * se_histo_init
 * se_histo_output
 * se_histo_ray
 * se_histog_setup
 */

# include <dorade_headers.h>
# include "solo_editor_structs.h"
# include <ui.h>
# include <ui_error.h>
# include <dd_math.h>
# include <s2_protos.h>
# include <soloedit_protos.h>
# include <soloiv_core_protos.h>
# include <glib.h>

extern GString *gs_complaints;

# define SQM2KM 1.e-6
# define   SE_HST_NOCOPY 0
# define     SE_HST_COPY 1

static struct solo_edit_stuff *seds=NULL;
static struct solo_str_mgmt *se_spair_strings=NULL;
static FILE *histo_stream;
/* one open xy-listing file per command line, keyed by its struct ui_command */
static GHashTable *x_y_streams;
static double areaXval;

# define SE_HISTO_COLS 50	/* width of the bars and the scale */
# define SE_HISTO_TICKS 6	/* scale ticks, one every 10 columns */

/* c------------------------------------------------------------------------ */

/* Length of the bar for val on a scale of SE_HISTO_COLS columns starting
 * at min with inc per column. Never negative, never wider than the scale,
 * whatever the increment.
 */
static int se_histo_bar_len(float val, float min, float inc)
{
    float d = (val -min)/inc;

    if(!(d > 0))		/* also catches a NaN */
	  return(0);
    if(d > SE_HISTO_COLS)
	  return(SE_HISTO_COLS);
    return((int)d);
}
/* c------------------------------------------------------------------------ */

/* Copy s into the line buffer at offset at, if all of it fits ahead of the
 * newline and the terminator. Returns 0 if it does not fit.
 */
static int se_histo_put(char *buf, size_t size, long at, const char *s)
{
    size_t len = strlen(s);

    if(at < 0 || (size_t)at +len > size -2)
	  return(0);
    memcpy(buf +at, s, len);
    return(1);
}
/* c------------------------------------------------------------------------ */

/* End the line in the buffer at offset at, or as near the end of it as
 * there is room for the newline and the terminator.
 */
static void se_histo_eol(char *buf, size_t size, long at)
{
    if(at < 0)
	  at = 0;
    if((size_t)at > size -2)
	  at = size -2;
    buf[at++] = '\n';
    buf[at] = '\0';
}
/* c------------------------------------------------------------------------ */

/* Append a bar of nn H's at offset at in the buffer, clipped to fit, and
 * end the line.
 */
static void se_histo_bar(char *buf, size_t size, long at, int nn)
{
    if(at < 0)
	  at = 0;
    if((size_t)at > size -2)
	  at = size -2;
    for(; nn-- > 0 && (size_t)at < size -2; buf[at++] = 'H');
    se_histo_eol(buf, size, at);
}

/* c------------------------------------------------------------------------ */

int se_histo_output(void)
{
   struct solo_str_mgmt *ssm;
   struct solo_edit_stuff *seds;
   char str[512], mess[640];

   seds = return_sed_stuff();	/* solo editing struct */
   se_print_ssm_strings(seds->h_output);

   if(seds->histo_output_key == SE_HST_COPY) {
      if(!histo_stream) {
	 /* the sweep directory of this run unless the user named one */
	 slash_path_n(str, sizeof(str)
		      , *seds->histo_directory ? seds->histo_directory
		      : seds->sfic->directory_text);
	 g_strlcat(str, seds->histo_filename, sizeof(str));
	 if(strlen(seds->histo_comment)) {
	    g_strlcat(str, ".", sizeof(str));
	    se_fix_comment(seds->histo_comment);
	    g_strlcat(str, seds->histo_comment, sizeof(str));
	 }
	 if(!(histo_stream = fopen(str, "w"))) {
	    snprintf(mess, sizeof(mess), "Could not open histogram file : %s\n"
		    , str);
	    sii_message (mess);
	    return(0);
	 }
      }
      else {
	 fprintf(histo_stream, "\n\n");
      }
      ssm = seds->h_output;

      for(; ssm; ssm=ssm->next) {
	 fprintf(histo_stream, "%s", ssm->at);
      }
   }
   if(seds->histo_flush && histo_stream) {
      fflush(histo_stream);
   }
   return(1);
}
/* c------------------------------------------------------------------------ */

void se_histo_fin_irreg_areas(void)
{
    int ii, kk, nn, mark, min, max;
    float f, f_val, f_sum=0, rcp_inc, f_min, f_max, f_mode, f_median;
    float f_mean, f_sdev, f_sum2, f_inc;
    double d;
    char *a, *b, *c, *e, H='H', str[88], number[16];
    struct se_pairs *pair;
    struct solo_str_mgmt *ssm;
    struct solo_edit_stuff *seds;

    seds = return_sed_stuff();	/* solo editing struct */
    f_inc = seds->histo_increment;

    pair = seds->h_pairs;

# ifdef obsolete
    f_val = seds->histo_low;
    for(ii=0; ii < seds->histo_num_bins; ii++, f_val+=seds->histo_increment) {
	uii_printf("%8.1f %8.1f\n", f_val, *(seds->areas_array+ii) * SQM2KM);
    }
# endif

    for(; pair; pair=pair->next) {
	f_val = seds->histo_low + .5*f_inc;
	pair->f_sum = 0;
	for(ii=0; ii < seds->histo_num_bins; ii++, f_val+=f_inc) {
	    if(f_val < pair->f_low)
		  continue;
	    if(f_val > pair->f_high)
		  break;
	    pair->f_sum += *(seds->areas_array+ii) * SQM2KM;
	}	
	f_sum += pair->f_sum;
# ifdef obsolete
	uii_printf("From %6.1f to %6.1f: %8.1f sq.km.\n"
		  , pair->f_low, pair->f_high, f_sum);
# endif
    }
    ssm = se_pop_spair_string();
    pair = seds->h_pairs;
    f_min = f_max = pair->f_sum;

    for(; pair; pair=pair->next) {
	if(pair->f_sum >= f_max) {
	    f_max = pair->f_sum;
	    snprintf(ssm->at, SE_MAX_STRING,
 " From %7.1f to %7.1f contains the largest area: %8.1f sq.km.\n"
		    , pair->f_low, pair->f_high, f_max);
	}
	if(pair->f_sum < f_min)
	      f_min = pair->f_sum;
    }
    se_append_string(&seds->h_output, ssm);

    ssm = se_pop_spair_string();
    snprintf(ssm->at, SE_MAX_STRING,
	    "      Low area: %8.1f sq.km.\n", seds->low_area * SQM2KM);
    se_append_string(&seds->h_output, ssm);

    ssm = se_pop_spair_string();
    snprintf(ssm->at, SE_MAX_STRING,
	    "     High area: %8.1f sq.km.\n", seds->high_area * SQM2KM);
    se_append_string(&seds->h_output, ssm);

    ssm = se_pop_spair_string();
    snprintf(ssm->at, SE_MAX_STRING,
	    "Histogram area: %8.1f sq.km.\n", f_sum);
    se_append_string(&seds->h_output, ssm);
    
    f_inc = (f_max -f_min)/SE_HISTO_COLS;
    if(!(f_inc > 0)) {		/* all the areas are the same */
	f_inc = 1./SE_HISTO_COLS;
    }
    rcp_inc = 1./f_inc;;
    snprintf(str, sizeof(str), "%7.1f to %7.1f ", f_min, f_max); e = str +strlen(str);

    memset(str, ' ', sizeof(str));
    for(kk=0; kk < SE_HISTO_TICKS; kk++) {
	snprintf(number, sizeof(number), "%9.1f", f_min +kk*10*f_inc);
	if(!se_histo_put(str, sizeof(str), (e-8-str) +10*kk, number))
	      break;
    }
    se_histo_eol(str, sizeof(str), (e-8-str) +10*SE_HISTO_TICKS);
    ssm = se_pop_spair_string();
    strcpy(ssm->at, str);
    se_append_string(&seds->h_output, ssm);

    memset(str, ' ', sizeof(str));
    for(kk=0; kk < SE_HISTO_TICKS; kk++) {
	if(!se_histo_put(str, sizeof(str), (e-str) +10*kk, "|"))
	      break;
    }
    se_histo_eol(str, sizeof(str), (e-str) +10*SE_HISTO_TICKS);
    ssm = se_pop_spair_string();
    strcpy(ssm->at, str);
    se_append_string(&seds->h_output, ssm);

    pair = seds->h_pairs;

    for(; pair; pair=pair->next) {
	ssm = se_pop_spair_string();
	c = ssm->at;
	nn = se_histo_bar_len(pair->f_sum, f_min, f_inc);
	snprintf(c, SE_MAX_STRING, "%7.1f to %7.1f ", pair->f_low, pair->f_high);
	c += strlen(c);

	if( nn <= 0  && f_sum )
	    { nn = 1; }
	se_histo_bar(ssm->at, SE_MAX_STRING, c -ssm->at, nn);
	se_append_string(&seds->h_output, ssm);
    }
    return;
}
/* c------------------------------------------------------------------------ */

void se_histo_fin_irreg_counts(void)
{
    int ii, kk, nn=0, mark, med;
    gint64 min, max, step;
    float f, f_val, f_sum, ff_sum, f_inc, rcp_inc, f_mode, f_mean, f_sdev;
    float f_median;
    double d;
    char *a, *b, *c, *e, H='H', str[88], number[16];
    struct se_pairs *pair;
    struct solo_str_mgmt *ssm;
    struct solo_edit_stuff *seds;

    seds = return_sed_stuff();	/* solo editing struct */

    pair = seds->h_pairs;
    f_inc = seds->histo_increment;

    for(; pair; pair=pair->next) {
	f_val = seds->histo_low + 0.5 * f_inc;
	pair->sum = 0;
	for(ii=0; ii < seds->histo_num_bins; ii++, f_val+=f_inc) {
	    if(f_val < pair->f_low)
		  continue;
	    if(f_val > pair->f_high)
		  break;
	    pair->sum += *(seds->counts_array+ii);
	}	
# ifdef obsolete
	uii_printf("From %6.1f to %6.1f: %8.1f sq.km.\n"
		  , pair->f_low, pair->f_high, f_sum);
# endif
    }
    pair = seds->h_pairs;

    min = max = pair->sum;
    for(; pair; pair=pair->next) {
	if(pair->sum >= max) {
	    max = pair->sum;
	    f_mode = .5*(pair->f_low +pair->f_high);
	}
	if(pair->sum < min)
	      min = pair->sum;
    }
    ssm = se_pop_spair_string();
    snprintf(ssm->at, SE_MAX_STRING,
	"  Mode: %8.2f\n", f_mode);
    se_append_string(&seds->h_output, ssm);

    f_inc = (max -min)/(double)SE_HISTO_COLS;
    if(f_inc < 1./SE_HISTO_COLS) {
	f_inc = 1./SE_HISTO_COLS;
    }
    step = 10*f_inc+.5;		/* counts between ticks, at least one */
    if(step < 1) {
	step = 1;
    }
    rcp_inc = 1./f_inc;
    snprintf(str, sizeof(str), "%8.2f to %8.2f", f_inc, f_inc); e = str +strlen(str);

    memset(str, ' ', sizeof(str));
    for(kk=0; kk < SE_HISTO_TICKS && min +kk*step <= max; kk++) {
	snprintf(number, sizeof(number), "%7" G_GINT64_FORMAT, min +kk*step);
	if(!se_histo_put(str, sizeof(str), (e-6-str) +10*kk, number))
	      break;
    }
    se_histo_eol(str, sizeof(str), (e-6-str) +10*kk);
    ssm = se_pop_spair_string();
    strcpy(ssm->at, str);
    se_append_string(&seds->h_output, ssm);

    memset(str, ' ', sizeof(str));
    for(kk=0; kk < SE_HISTO_TICKS && min +kk*step <= max; kk++) {
	if(!se_histo_put(str, sizeof(str), (e+1-str) +10*kk, "|"))
	      break;
    }
    se_histo_eol(str, sizeof(str), (e+1-str) +10*kk);
    ssm = se_pop_spair_string();
    strcpy(ssm->at, str);
    se_append_string(&seds->h_output, ssm);
    pair = seds->h_pairs;
    
    for(; pair; pair=pair->next) {
	ssm = se_pop_spair_string();
	c = ssm->at;
	nn = se_histo_bar_len(pair->sum, min, f_inc);
	snprintf(c, SE_MAX_STRING, "%8.2f to %8.2f ", pair->f_low, pair->f_high);
	c += strlen(c);
	if( nn <= 0 && pair->sum > 0 )
	    { nn = 1; }
	se_histo_bar(ssm->at, SE_MAX_STRING, c -ssm->at, nn);
	se_append_string(&seds->h_output, ssm);
    }
    return;
}
/* c------------------------------------------------------------------------ */

void se_histo_fin_areas(char *name)
{
    int ii, kk, nn, mark, min, max;
    float f, f_val, f_sum, rcp_inc, f_min, f_max, f_mode, f_median;
    float f_mean, f_sdev, f_sum2, f_inc;
    DD_TIME dts;
    double d, d_mean;
    gint64 total;
    char *a, *b, *c, *e, H='H', str[88], number[16];
    struct se_pairs *pair;
    struct solo_str_mgmt *ssm;
    struct solo_edit_stuff *seds;

    seds = return_sed_stuff();	/* solo editing struct */

    se_push_all_ssms(&seds->h_output);

    ssm = se_pop_spair_string();
    b = (H_IRREG SET_IN seds->histo_key) ? "irregular intervals of " :
	  "regular intervals of ";
    snprintf(ssm->at, SE_MAX_STRING, "Areas Histogram in %s%s\n"
	    , b, seds->histogram_field);
    se_append_string(&seds->h_output, ssm);

    ssm = se_pop_spair_string(); a = ssm->at;
    dts.time_stamp = seds->histo_start_time;
    snprintf(a, SE_MAX_STRING, "From %s to ",  dts_print(d_unstamp_time(&dts)));
    a += strlen(a);
    dts.time_stamp = seds->histo_stop_time;
    snprintf(a, SE_MAX_STRING - (a - ssm->at), "%s for %s at %.1f deg.\n"
	    , dts_print(d_unstamp_time(&dts)), seds->histo_radar_name
	    , seds->histo_fixed_angle);

    se_append_string(&seds->h_output, ssm);

    ssm = se_pop_spair_string();
    snprintf(ssm->at, SE_MAX_STRING,
	    "       Missing: %8" G_GINT64_FORMAT " gates\n"
	    , seds->histo_missing_count);
    se_append_string(&seds->h_output, ssm);

    ssm = se_pop_spair_string();
    snprintf(ssm->at, SE_MAX_STRING,
	    "   Points below:%8" G_GINT64_FORMAT " gates\n"
	    , seds->low_count);
    se_append_string(&seds->h_output, ssm);

    ssm = se_pop_spair_string();
    snprintf(ssm->at, SE_MAX_STRING,
	    "   Points above:%8" G_GINT64_FORMAT " gates\n"
	    , seds->high_count);
    se_append_string(&seds->h_output, ssm);

    ssm = se_pop_spair_string();
    snprintf(ssm->at, SE_MAX_STRING,
	    "Points between: %8" G_GINT64_FORMAT " gates\n"
	    , seds->medium_count);
    se_append_string(&seds->h_output, ssm);

# ifdef obsolete
    nn = seds->low_count + seds->high_count +seds->medium_count;
    f_mean = seds->histo_sum/nn;
    f_sdev = sqrt((((double)nn*seds->histo_sum_sq -f_mean*f_mean)
			   /((double)nn*(nn-1))));
# else
    total = seds->medium_count;
    d_mean = seds->histo_sum/total;
    d = (seds->histo_sum_sq -total*d_mean*d_mean)/(double)(total-1);
    f_mean = d_mean;
    f_sdev = d > 0 ? sqrt(d) : 0; /* rounding can leave d just below 0 */
# endif
    ssm = se_pop_spair_string();
    snprintf(ssm->at, SE_MAX_STRING,
	    "  Mean: %7.1f\n", f_mean);
    se_append_string(&seds->h_output, ssm);

    ssm = se_pop_spair_string();
    snprintf(ssm->at, SE_MAX_STRING,
	    "  Sdev: %7.1f\n", f_sdev);
    se_append_string(&seds->h_output, ssm);

    if(total <= 1) {
	mark = 0;
	return;
    }

    f_inc = seds->histo_increment;
    f_mode = f_val = seds->histo_low + 0.5 * f_inc;
    f_min = f_max = *seds->areas_array;
    f_sum = 0;

    for(ii=0; ii < seds->histo_num_bins; ii++, f_val+=f_inc) {
	f = *(seds->areas_array+ii);
	f_sum += f;

	if(f > f_max) {
	    f_max = f;
	    f_mode = f_val;
	}
	if(f < f_min) {
	    f_min = f;
	}
    }

    f_sum2 = 0;
    f_val = seds->histo_low + 0.5 * f_inc;
    for(ii=0; ii < seds->histo_num_bins; ii++, f_val+=f_inc) {
	f = *(seds->areas_array+ii);
	if((f_sum2 += f) >= .5*f_sum) {
	    f_median = f_val;
	    break;
	}
    }
    ssm = se_pop_spair_string();
    snprintf(ssm->at, SE_MAX_STRING,
	    "Median: %7.1f\n", f_median);
    se_append_string(&seds->h_output, ssm);

    if(H_IRREG SET_IN seds->histo_key) {
	se_histo_fin_irreg_areas();
	return;
    }
    ssm = se_pop_spair_string();
    snprintf(ssm->at, SE_MAX_STRING,
	"  Mode: %7.1f\n", f_mode);
    se_append_string(&seds->h_output, ssm);

    ssm = se_pop_spair_string();
    snprintf(ssm->at, SE_MAX_STRING,
	    "      Low area: %8.1f sq.km.\n", seds->low_area * SQM2KM);
    se_append_string(&seds->h_output, ssm);

    ssm = se_pop_spair_string();
    snprintf(ssm->at, SE_MAX_STRING,
	    "     High area: %8.1f sq.km.\n", seds->high_area * SQM2KM);
    se_append_string(&seds->h_output, ssm);

    ssm = se_pop_spair_string();
    snprintf(ssm->at, SE_MAX_STRING,
	    "Histogram area: %8.1f sq.km.      Volume: %.6f\n"
	    , f_sum * SQM2KM, areaXval * .001 * 1.e-6 );
    se_append_string(&seds->h_output, ssm);
    
    f_inc = (f_max -f_min)/SE_HISTO_COLS;
    if(!(f_inc > 0)) {		/* all the areas are the same: 1 sq.km. scale */
	f_inc = 1./(SQM2KM*SE_HISTO_COLS);
    }
    rcp_inc = 1./f_inc;;
    snprintf(str, sizeof(str), "%7.1f ", f_val); e = str +strlen(str);

    memset(str, ' ', sizeof(str));
    for(kk=0; kk < SE_HISTO_TICKS; kk++) {
	snprintf(number, sizeof(number), "%9.1f", (f_min +kk*10*f_inc)*SQM2KM);
	if(!se_histo_put(str, sizeof(str), (e-8-str) +10*kk, number))
	      break;
    }
    se_histo_eol(str, sizeof(str), (e-8-str) +10*SE_HISTO_TICKS);
    ssm = se_pop_spair_string();
    strcpy(ssm->at, str);
    se_append_string(&seds->h_output, ssm);

    memset(str, ' ', sizeof(str));
    for(kk=0; kk < SE_HISTO_TICKS; kk++) {
	if(!se_histo_put(str, sizeof(str), (e-str) +10*kk, "|"))
	      break;
    }
    se_histo_eol(str, sizeof(str), (e-str) +10*SE_HISTO_TICKS);
    ssm = se_pop_spair_string();
    strcpy(ssm->at, str);
    se_append_string(&seds->h_output, ssm);

    f_val = seds->histo_low + 0.5 * seds->histo_increment;

    for(ii=0; ii < seds->histo_num_bins; ii++, f_val+=seds->histo_increment) {
	nn = se_histo_bar_len(*(seds->areas_array+ii), f_min, f_inc);
	snprintf(str, sizeof(str), "%7.1f ", f_val); c = str +strlen(str);
	if( nn <= 0 && *(seds->areas_array+ii) > 0 )
	    { nn = 1; }
	se_histo_bar(str, sizeof(str), c -str, nn);
	ssm = se_pop_spair_string();
	strcpy(ssm->at, str);
	se_append_string(&seds->h_output, ssm);
    }
    return;
}
/* c------------------------------------------------------------------------ */

void se_histo_fin_counts(void)
{
    int ii, nn=0, mark, med;
    gint64 kk, mm, min, max, step;
    float f, f_val, f_sum, ff_sum, f_inc, rcp_inc, f_mode, f_mean, f_sdev;
    float f_median;
    DD_TIME dts;
    double d, d_mean;
    gint64 total;
    char *a, *b, *c, *e, H='H', str[88], number[16];
    struct se_pairs *pair;
    struct solo_str_mgmt *ssm;
    struct solo_edit_stuff *seds;

    seds = return_sed_stuff();	/* solo editing struct */

    se_push_all_ssms(&seds->h_output);

# ifdef obsolete
    f_val = seds->histo_low + 0.5 * seds->histo_increment;
    for(ii=0; ii < seds->histo_num_bins; ii++, f_val+=seds->histo_increment) {
	uii_printf("%7.1f %7d counts\n", f_val, *(seds->counts_array+ii));
    }
# endif

    ssm = se_pop_spair_string();
    b = (H_IRREG SET_IN seds->histo_key) ? "irregular intervals of " :
	  "regular intervals of ";
    snprintf(ssm->at, SE_MAX_STRING, "Counts Histogram in %s%s\n"
	    , b, seds->histogram_field);
    se_append_string(&seds->h_output, ssm);

    ssm = se_pop_spair_string(); a = ssm->at;
    dts.time_stamp = seds->histo_start_time;
    snprintf(a, SE_MAX_STRING, "From %s to ",  dts_print(d_unstamp_time(&dts)));
    a += strlen(a);
    dts.time_stamp = seds->histo_stop_time;
    snprintf(a, SE_MAX_STRING - (a - ssm->at), "%s for %s at %.1f deg.\n"
	    , dts_print(d_unstamp_time(&dts)), seds->histo_radar_name
	    , seds->histo_fixed_angle);

    se_append_string(&seds->h_output, ssm);

    ssm = se_pop_spair_string();
    snprintf(ssm->at, SE_MAX_STRING,
	    "       Missing: %8" G_GINT64_FORMAT " gates\n"
	    , seds->histo_missing_count);
    se_append_string(&seds->h_output, ssm);

    ssm = se_pop_spair_string();
    snprintf(ssm->at, SE_MAX_STRING,
	    "   Points below:%8" G_GINT64_FORMAT " gates\n"
	    , seds->low_count);
    se_append_string(&seds->h_output, ssm);

    ssm = se_pop_spair_string();
    snprintf(ssm->at, SE_MAX_STRING,
	    "   Points above:%8" G_GINT64_FORMAT " gates\n"
	    , seds->high_count);
    se_append_string(&seds->h_output, ssm);

    ssm = se_pop_spair_string();
    snprintf(ssm->at, SE_MAX_STRING,
	    "Points between: %8" G_GINT64_FORMAT " gates\n"
	    , seds->medium_count);
    se_append_string(&seds->h_output, ssm);

# ifdef obsolete
    nn = seds->low_count + seds->high_count +seds->medium_count;
    f_mean = seds->histo_sum/nn;
    f_sdev = sqrt((((double)nn*seds->histo_sum_sq -f_mean*f_mean)
			   /((double)nn*(nn-1))));
# else
    total = seds->medium_count;
    d_mean = seds->histo_sum/total;
    d = (seds->histo_sum_sq -total*d_mean*d_mean)/(double)(total-1);
    f_mean = d_mean;
    f_sdev = d > 0 ? sqrt(d) : 0; /* rounding can leave d just below 0 */
# endif
    ssm = se_pop_spair_string();
    snprintf(ssm->at, SE_MAX_STRING,
	    "  Mean: %8.2f\n", f_mean);
    se_append_string(&seds->h_output, ssm);

    ssm = se_pop_spair_string();
    snprintf(ssm->at, SE_MAX_STRING,
	    "  Sdev: %8.2f\n", f_sdev);
    se_append_string(&seds->h_output, ssm);

    if(total <= 1) {
	mark = 0;
	return;
    }

    f_mode = f_val = seds->histo_low + 0.5 * seds->histo_increment;
    min = max = *seds->counts_array;
    f_sum = ff_sum = kk = mm = med = 0;


    for(ii=0; ii < seds->histo_num_bins; ii++, f_val+=seds->histo_increment) {
	kk = *(seds->counts_array+ii);
	f_sum += f_val*kk;
	ff_sum += f_val*f_val*kk;

	if(kk > max) {
	    max = kk;
	    f_mode = f_val;
	}
	if(kk < min) min = kk;
	mm += kk;
	if(!med && 2*mm >= total) {
	    med = YES;
	    f_median = f_val;
	}
    }
    ssm = se_pop_spair_string();
    snprintf(ssm->at, SE_MAX_STRING,
	    "Median: %8.2f\n", f_median);
    se_append_string(&seds->h_output, ssm);

    if(H_IRREG SET_IN seds->histo_key) {
	se_histo_fin_irreg_counts();
	return;
    }
    ssm = se_pop_spair_string();
    snprintf(ssm->at, SE_MAX_STRING,
	"  Mode: %8.2f\n", f_mode);
    se_append_string(&seds->h_output, ssm);

    f_val = seds->histo_low + 0.5 * seds->histo_increment;
    f_inc = (max -min)/(double)SE_HISTO_COLS;
    if(f_inc < 1./SE_HISTO_COLS) {
	f_inc = 1./SE_HISTO_COLS;
    }
    step = 10*f_inc+.5;		/* counts between ticks, at least one */
    if(step < 1) {
	step = 1;
    }
    rcp_inc = 1./f_inc;;
    snprintf(str, sizeof(str), "%8.2f ", f_val); e = str +strlen(str);

    memset(str, ' ', sizeof(str));
    for(kk=0; kk < SE_HISTO_TICKS && min +kk*step <= max; kk++) {
	snprintf(number, sizeof(number), "%7" G_GINT64_FORMAT, min +kk*step);
	if(!se_histo_put(str, sizeof(str), (e-5-str) +10*kk, number))
	      break;
    }
    se_histo_eol(str, sizeof(str), (e-5-str) +10*kk);
    ssm = se_pop_spair_string();
    strcpy(ssm->at, str);
    se_append_string(&seds->h_output, ssm);

    memset(str, ' ', sizeof(str));
    for(kk=0; kk < SE_HISTO_TICKS && min +kk*step <= max; kk++) {
	if(!se_histo_put(str, sizeof(str), (e-str) +10*kk, "|"))
	      break;
    }
    se_histo_eol(str, sizeof(str), (e-str) +10*kk);
    ssm = se_pop_spair_string();
    strcpy(ssm->at, str);
    se_append_string(&seds->h_output, ssm);

    for(ii=0; ii < seds->histo_num_bins; ii++, f_val+=seds->histo_increment) {
	nn = se_histo_bar_len(*(seds->counts_array+ii), min, f_inc);
	snprintf(str, sizeof(str), "%8.2f ", f_val); c = str +strlen(str);
	if( nn <= 0 && *(seds->counts_array+ii) > 0 )
	    { nn = 1; }
	se_histo_bar(str, sizeof(str), c -str, nn);
	ssm = se_pop_spair_string();
	strcpy(ssm->at, str);
	se_append_string(&seds->h_output, ssm);
    }

    return;
}
/* c------------------------------------------------------------------------ */

void se_histo_init(struct solo_edit_stuff *seds)
{
    int nb;
    struct se_pairs *pair;

    seds->low_count =
	  seds->medium_count =
		seds->high_count =
		      seds->histo_sum =
			    seds->histo_sum_sq = 0;

    if(!(H_AREAS SET_IN seds->histo_key || H_BINS SET_IN seds->histo_key)) {
	seds->histo_key |= H_BINS;
    }

    if(H_IRREG SET_IN seds->histo_key) { /* find min and max */
	nb = H_BIN_MAX;
	pair = seds->h_pairs;
	seds->histo_low = pair->f_low;
	seds->histo_high = pair->f_high;

	for(pair=pair->next; pair; pair=pair->next) {
	    if(pair->f_low < seds->histo_low)
		  seds->histo_low = pair->f_low;
	    if(pair->f_high > seds->histo_high)
		  seds->histo_high = pair->f_high;
	}
	seds->histo_increment = (seds->histo_high -seds->histo_low)/nb;
    }
    else {
	/* a last partial bin takes the values up to "high" */
	nb = ceil(((double)seds->histo_high -seds->histo_low)
		  /seds->histo_increment -1.e-4);
	if(nb < 1)
	    nb = 1;
    }

    if(H_AREAS SET_IN seds->histo_key) {	/* set up for areas */
	free(seds->areas_array);
	seds->areas_array = (float *)malloc((nb+1)*sizeof(float));
	memset(seds->areas_array, 0, (nb+1)*sizeof(float));
	seds->low_area = seds->high_area = 0;
    }
    else {			/* counts! */
	free(seds->counts_array);
	seds->counts_array = (int *)malloc((nb+1)*sizeof(int));
	memset(seds->counts_array, 0, (nb+1)*sizeof(int));
    }
    seds->histo_num_bins = nb;
    seds->histo_missing_count = 0;
    return;
}
/* c------------------------------------------------------------------------ */

/* Can bins be made from the current settings? */
static int se_histo_bins_ok(struct solo_edit_stuff *seds)
{
    struct se_pairs *pair;
    float low, high;

    if(H_IRREG SET_IN seds->histo_key) {
	low = seds->h_pairs->f_low;
	high = seds->h_pairs->f_high;
	for(pair=seds->h_pairs->next; pair; pair=pair->next) {
	    if(pair->f_low < low)
		  low = pair->f_low;
	    if(pair->f_high > high)
		  high = pair->f_high;
	}
	return(high > low);
    }
    /* the upper limit keeps the bin arrays and the listing sane */
    return(seds->histo_high > seds->histo_low && seds->histo_increment > 0
	   && ((double)seds->histo_high -seds->histo_low)
	   /seds->histo_increment <= 100000);
}
/* c------------------------------------------------------------------------ */

int 
se_histo_ray (	/* #do-histogram# */
    int arg,
    struct ui_command *cmds
)	
{
    /* 
     * this routine does a histogram for this pass
     * on the specified field 
     * using the boundary mask
     */
# define PIOVR360 .00872664626
    struct ui_command *cmdq=cmds+1; /* point to the first argument */
    static int ready = NO;	/* bins set up for this run */
    int ii, jj, kk, mm, nn, pn, sn, bad, mark;
    int nc, ndx_ss;
    double d, dr, r1, r2;
    struct dd_ray_sector *ddrc;
    float scale, bias, area, *rr;
    float *low_area, *high_area, *between_area;
    int *low_counts, *high_counts, *between_counts;
    char *name, radar[12], histo_title[88];
    static char file_name[128];

    struct solo_edit_stuff *seds;
    struct dd_general_info *dgi;
    struct dds_structs *dds;

    short *ss, *zz, *bnd, xx;
    /* boundary mask is set to 1 if the corresponding cell satisfies
     * conditions of the boundaries
     */

    seds = return_sed_stuff();	/* solo editing struct */
    name = seds->histogram_field;
    if(seds->finish_up) {
	if(!ready) {		/* no ray got as far as the bins */
	    uii_printf("No histogram: no ray was processed\n");
	    return(1);
	}
	if(H_BINS SET_IN seds->histo_key) 
	      se_histo_fin_counts();
	else
	      se_histo_fin_areas(name);
	se_histo_output();
	return(1);
    }
    if(seds->process_ray_count == 1) {
	ready = NO;
    }
    if(seds->use_boundary && seds->boundary_exists && !seds->num_segments) {
	return(1);		/* ray does not intersect the boundary */
    }
    sn = strlen(name);
    bnd = (short *) seds->boundary_mask;
    dgi = dd_window_dgi(seds->se_frame);
    dds = dgi->dds;

    if((pn = dd_find_field(dgi, name)) < 0) {
	uii_printf("Source parameter %s not found for copy\n", name);
	seds->punt = YES;
	return(-1);
    }
# ifdef NEW_ALLOC_SCHEME
    ss = (short *)dds->qdat_ptrs[pn];
# else
    ss = (short *)((char *)dds->rdat[pn] +sizeof(struct paramdata_d));
# endif
    bad = dds->parm[pn]->bad_data;
    scale = dds->parm[pn]->parameter_scale;
    bias = dds->parm[pn]->parameter_bias;
    rr = dds->celv->dist_cells;
    dr = *(rr+1) - (*rr);

    if(!ready) {
	if(!se_histo_bins_ok(seds)) {
	    sii_message("do-histogram needs regular-histogram-parameters with "
			"high > low and increment > 0, or irregular bins "
			"that span a range\n");
	    seds->punt = YES;
	    return(-1);
	}
	ready = YES;
	seds->histo_start_time = dgi->time;
	seds->histo_fixed_angle = dgi->dds->swib->fixed_angle;
	strcpy(seds->histo_radar_name
	       , dd_radar_namec(dgi->dds->radd->radar_name));
	/*
	 * set up for this run
	 * create a file name from the first ray
	 */
	dd_file_name("hgm", (long)seds->histo_start_time
		     , seds->histo_radar_name, 0, seds->histo_filename);
	se_histo_init(seds);
	areaXval = 0;
    }
    nc = dgi->clip_gate +1;
    seds->histo_stop_time = dgi->time;

    /*
     * loop through the data
     */

    for(ndx_ss=0; ndx_ss < nc; ndx_ss++) {

	if(!(*(bnd+ndx_ss)))
	      continue;

	if((xx = *(ss+ndx_ss)) == bad ) {
	    seds->histo_missing_count++;
	    continue;
	}

	/* bin in physical units: the limits and increment need not fall on
	 * stored values, and the field may have a bias
	 */
	d = ((double)xx -bias)/scale;
	if((float)d < seds->histo_low)
	    pn = -1;
	else if((float)d >= seds->histo_high)
	    pn = 1;
	else {
	    pn = 0;
	    /* the small offset keeps a value on a bin edge in the upper bin */
	    kk = floor((d -seds->histo_low)/seds->histo_increment +1.e-4);
	    if(kk < 0)
		kk = 0;
	    if(kk >= seds->histo_num_bins)
		kk = seds->histo_num_bins -1;
	}

	if(H_BINS SET_IN seds->histo_key) {
	    if(pn < 0) {
		seds->low_count++;
	    }
	    else if(pn > 0) {
		seds->high_count++;
	    }
	    else {
		seds->medium_count++;
		(*(seds->counts_array+kk))++;
		seds->histo_sum += d;
		seds->histo_sum_sq += d*d;
	    }
	}
	else {			/* areas! */
	    if(ndx_ss) {
# ifdef obsolete
		dr = *(rr+ndx_ss) -(*(rr+ndx_ss-1));
# endif
		r1 = *(rr+ndx_ss-1);
		r2 = *(rr+ndx_ss);
	    }
	    else {
		r1 = 0;
		r2 = *rr;
	    }
	    ddrc = dd_ray_coverage
		  (dgi, dgi->source_rat, seds->sweep_ray_count, 0);
# ifdef obsolete
	    area = fabs(ddrc->sector) * PIOVR360 *
		  (2.* (*(rr+ndx_ss))*dr +SQ(dr));
# endif
	    area = fabs(ddrc->sector) * PIOVR360 * ( SQ(r2) - SQ(r1) );
		
	    if(pn < 0) {
		seds->low_count++;
		seds->low_area += area;
	    }
	    else if(pn > 0) {
		seds->high_count++;
		seds->high_area += area;
	    }
	    else {
		seds->medium_count++;
		areaXval += area * d;
		*(seds->areas_array+kk) += area;
		seds->histo_sum += d;
		seds->histo_sum_sq += d*d;
	    }
	}
    }
    return(1);
}
/* c------------------------------------------------------------------------ */

int se_histog_setup(int arg, struct ui_command *cmds)	
{
    /* #area-histogram# */
    /* #count-histogram# */
    /* #irregular-histogram-bin# */
    /* #regular-histogram-parameters# */
    /* #histogram-comment# */
    /* #histogram-directory# */
    /* #new-histogram-file# */
    /* #append-histogram-to-file# */
    /* #dont-append-histogram-to-file# */
    /* #map-boundary# */
    /* #site-list# */
    /* #show-site-values# */
    /* ## */
    /* ## */
    /* ## */
    /* ## */
    /* ## */

    struct ui_command *cmdq=cmds+1; /* point to the first argument */
    int ii, nn, mark, size, ww, skip;
    char *a, *bb, *gg, str[256];
    static char gauge_dir[256], *gauge_file;
    char *buf;
    struct solo_edit_stuff *seds;
    float f, f_low, f_high, f_inc;
    struct se_pairs *hp, *hpn;
    struct solo_str_mgmt *ssm;
    struct zmap_points *zmpc;
    static int site_list_count = 0;


    seds = return_sed_stuff();

    if(strncmp(cmds->uc_text, "area-histogram", 9) == 0 ||
       strncmp(cmds->uc_text, "count-histogram", 9) == 0) {
	g_strlcpy(seds->histogram_field, cmdq->uc_text
		  , sizeof(seds->histogram_field));
	seds->num_irreg_bins = 0;
	for(hp=seds->h_pairs; hp;) { /* free irreg pairs if any */
	    hpn = hp->next;
	    free(hp);
	    hp = hpn;
	}	      
	seds->h_pairs = NULL;
	seds->histo_key = strncmp(cmds->uc_text, "area-histogram", 9) == 0
	      ? H_AREAS : H_BINS;
    }
    else if(strncmp(cmds->uc_text, "irregular-histogram-bin", 11) == 0) {
	seds->histo_key |= H_IRREG;
	seds->num_irreg_bins++;
	hp = (struct se_pairs *)malloc(sizeof(struct se_pairs));
	memset(hp, 0, sizeof(struct se_pairs));
	if(!seds->h_pairs) {
	    seds->h_pairs = hp;
	}
	else {
	    seds->h_pairs->last->next = hp;
	}
	seds->h_pairs->last = hp;
	hp->f_low = (cmdq++)->uc_v.us_v_float;
	hp->f_high = (cmdq++)->uc_v.us_v_float;
    }
    else if(strncmp(cmds->uc_text, "regular-histogram-parameters", 11) == 0) {
	seds->histo_key |= H_REG;
	seds->histo_low = (cmdq++)->uc_v.us_v_float;
	seds->histo_high = (cmdq++)->uc_v.us_v_float;
	seds->histo_increment = (cmdq++)->uc_v.us_v_float;
    }
    else if(strncmp(cmds->uc_text, "histogram-comment", 15) == 0) {
	se_unquote_string(str, cmdq->uc_text);
	g_strlcpy(seds->histo_comment, str, sizeof(seds->histo_comment));
	seds->histo_output_key = SE_HST_COPY;
    }
    else if(strncmp(cmds->uc_text, "histogram-directory", 15) == 0 ||
	    strncmp(cmds->uc_text, "xy-directory", 6) == 0) {
	se_unquote_string(str, cmdq->uc_text);
	g_strlcpy(seds->histo_directory, str, sizeof(seds->histo_directory));
	seds->histo_output_key = SE_HST_COPY;
    }
    else if(strncmp(cmds->uc_text, "histogram-flush", 15) == 0) {
       seds->histo_flush = YES;
    }
    else if(strncmp(cmds->uc_text, "new-histogram-file", 11) == 0) {
	if(histo_stream) {
	    fclose(histo_stream);
	    histo_stream = NULL;
	}
	seds->histo_output_key = SE_HST_COPY;
    }
    else if(strncmp(cmds->uc_text, "append-histogram-to-file", 11) == 0) {
	seds->histo_output_key = SE_HST_COPY;
    }
    else if(strncmp(cmds->uc_text, "dont-append-histogram-to-file", 11) == 0) {
	seds->histo_output_key = SE_HST_NOCOPY;
    }
    else if(strncmp(cmds->uc_text, "map-boundary", 7) == 0) {
       skip = 1;
       se_unquote_string(str, cmdq->uc_text);
       bb = str;
       if( strcmp( str, "test" ) == 0 ) {
	  bb = "/scr/hotlips/oye/spol/cases/bnd.square";
	  bb = "/scr/hotlips/oye/src/spol/misc/tfb.txt";
       }
       mark = 0;
       size = 0;		/* stays 0 for a file with no points */
       if( strcmp( str, "cases" ) == 0 ) {
	  bb = "/scr/hotlips/oye/spol/cases/walnut10";
	  skip = 5;
       }
	buf = absorb_zmap_bnd( bb, skip, &size );
	if( buf ) {
	    if( size > 0 )
		{ se_unpack_bnd_buf( buf, size ); }
	    free( buf );
	}
    }
    else if(strncmp(cmds->uc_text, "site-list", 9) == 0) {
	if( !site_list_count++ ) {
	    if( ( gg = getenv( "GAUGES_DIR" )) ||
		( gg = getenv( "RAIN_GAUGES_DIR" )) ) {
		slash_path_n( gauge_dir, sizeof( gauge_dir ), gg );
	    }
	    else {
		slash_path( gauge_dir, "/scr/hotlips/oye/spol/cases" );
	    }
	    gauge_file = gauge_dir + strlen( gauge_dir );
	}

	se_unquote_string(str, cmdq->uc_text);
	bb = str;

	if( strcmp( str, "test" ) == 0 ) {
	    bb = "/scr/hotlips/oye/spol/cases/walnut_gauges";
	    bb = "/scr/hotlips/oye/src/spol/misc/precip98_gauges.txt";
	}
	else if( !( gg = strchr( str, '/' ))) {
	    /* we do not have a full path name
	     */
	    g_strlcpy( gauge_file, str
		       , sizeof( gauge_dir ) - ( gauge_file - gauge_dir ));
	    bb = gauge_dir;
	}
	/* code for these routines is in "se_bnd.c"
	 */
	absorb_zmap_pts( &seds->top_zmap_list, bb );
    }
    else if(strncmp(cmds->uc_text, "show-site-values", 7) == 0) {
	if( !seds->top_zmap_list ) {
	    uii_printf( "No zmap lists exist!\n" );
	    return(1);
	}
	if( !seds->curr_zmap_list ) {
	    seds->curr_zmap_list = seds->top_zmap_list;
	}
	bb = (cmdq++)->uc_text;	/* field name */
	if(cmdq->uc_ctype == UTT_END ) {
	    ww = 0;
	}
	else {
	    /* an optional extra token is not converted by the parser */
	    ww = atoi( cmdq->uc_text ); /* frame number */
	    if( ww < 0 )
		{ ww = 0; }
	    else if( ww > 0 && ww <= 6 )
		{ ww--; }
	    else
		{ ww = 0; }
	}
# ifdef obsolte
	ww = (cmdq++)->uc_v.us_v_float -1; /* frame number */
# endif
	if( !solo_return_wwptr( ww )->lead_sweep ) {
	    uii_printf( "Frame %d has no sweep\n", ww+1 );
	    return(1);
	}
	list_zmap_values( bb, ww );
    }
    else if(strncmp(cmds->uc_text, "select-site-list", 7) == 0) {
	bb = (cmdq++)->uc_text;	/* field name */
	for( zmpc = seds->top_zmap_list; zmpc ; zmpc = zmpc->next_list ) {
	    if( !strcmp( zmpc->list_id, bb ))
		{ break; }
	}
	if( zmpc ) {
	    seds->curr_zmap_list = zmpc;
	}
	else {
	    uii_printf( "zmap-list: %s cannot be found!\n", bb );
	    return( 1 );
	}
    }
    return(1);
}
/* c------------------------------------------------------------------------ */

int se_xy_stuff(int arg, struct ui_command *cmds)	
{
    /*
     *
     */
    struct ui_command *cmdq=cmds+1; /* point to the first argument */
    struct solo_edit_stuff *seds;
    struct dd_general_info *dgi;
    char *src_name, *dst_name;
    struct dds_structs *dds;
    int ii, jj, fn, fns, fnd, size=0, mark, ns, nd, nc, bad, bad_x, rescale=NO;
    char *a=NULL, *b=NULL, str[512];
    FILE *x_y_stream;
    unsigned short *bnd, *flag;
    short *ss, *tt, *zz;
    float srs_scale, rcp_scale, srs_bias, dst_scale, dst_bias, x, y;
    float rcp_yscale;
    DD_TIME dts;

    seds = return_sed_stuff();

    /* new-histogram-file is registered to this routine; it has no arguments */
    if(strncmp(cmds->uc_text, "new-histogram-file", 11) == 0) {
	return(seds->finish_up ? 1 : se_histog_setup(arg, cmds));
    }
    if(!x_y_streams)
	x_y_streams = g_hash_table_new(g_direct_hash, g_direct_equal);
    x_y_stream = (FILE *)g_hash_table_lookup(x_y_streams, cmds);

    src_name = (cmdq++)->uc_text;
    dst_name = (cmdq++)->uc_text;
    ns = strlen(src_name);
    nd = strlen(dst_name);

    dgi = dd_window_dgi(seds->se_frame);
    dds = dgi->dds;

    if(seds->finish_up) {
	if(x_y_stream) {
	    fclose(x_y_stream);
	    g_hash_table_remove(x_y_streams, cmds);
	}
	return(1);
    }

    if(seds->process_ray_count == 1) {
       if(strncmp(cmds->uc_text, "xy-listing", 3) == 0) { 

	  /* open file and write headers
	   */
	  dts.time_stamp = seds->histo_start_time = dgi->time;
	  strcpy(seds->histo_radar_name
		 , dd_radar_namec(dgi->dds->radd->radar_name));
	  if(x_y_stream) {	/* left by a run that did not finish */
	     fclose(x_y_stream);
	     g_hash_table_remove(x_y_streams, cmds);
	  }
	  slash_path_n(str, sizeof(str)
		       , *seds->histo_directory ? seds->histo_directory
		       : seds->sfic->directory_text);
	  dd_file_name("xyp", (long)seds->histo_start_time
		       , seds->histo_radar_name, 0, str+strlen(str));
	  if(strlen(seds->histo_comment)) {
	     g_strlcat(str, ".", sizeof(str));
	     se_fix_comment(seds->histo_comment);
	     g_strlcat(str, seds->histo_comment, sizeof(str));
	  }
	  /* tack on the variable names
	   */
	  snprintf(str+strlen(str), sizeof(str) - strlen(str), ",%s,%s", src_name, dst_name);

	  if(!(x_y_stream = fopen(str, "w"))) {
	     g_string_append_printf
		 (gs_complaints, "Could not open xy-listing file : %s\n", str);
	     sii_message(gs_complaints->str);
	     seds->punt = YES;
	     return(0);
	  }
# ifdef obsolete
	  fprintf(x_y_stream, "#xy-radar: %s\n", seds->histo_radar_name);
	  fprintf(x_y_stream, "#xy-start-time: ");
	  d_unstamp_time(&dts);
	  fprintf(x_y_stream, "%02d%02d%02d%02d%02d%02d\n"
		  , dts.year -1900
		  , dts.month
		  , dts.day
		  , dts.hour
		  , dts.minute
		  , dts.second
		  );
	  fprintf(x_y_stream, "#xfield: %s\n", src_name);
	  fprintf(x_y_stream, "#yfield: %s\n", dst_name);
# endif
	  g_hash_table_insert(x_y_streams, cmds, x_y_stream);
       }
    }
    seds->histo_stop_time = dgi->time;
    nc = dds->celv->number_cells;
    bnd = seds->boundary_mask;

    if((fns = dd_find_field(dgi, src_name)) < 0) {
	uii_printf("Source parameter %s not found for xy-listing\n", src_name);
	seds->punt = YES;
	return(-1);
    }
    if((fnd = dd_find_field(dgi, dst_name)) < 0) {
	uii_printf("Source parameter %s not found for xy-listing\n", dst_name);
	seds->punt = YES;
	return(-1);
    }
    rcp_scale = 1./dgi->dds->parm[fns]->parameter_scale;
    rcp_yscale = 1./dgi->dds->parm[fnd]->parameter_scale;
    srs_bias = dgi->dds->parm[fns]->parameter_bias;
    dst_bias = dgi->dds->parm[fnd]->parameter_bias;
    ss = (short *)dds->qdat_ptrs[fns];
    tt = (short *)dds->qdat_ptrs[fnd];
    bad_x = dds->parm[fns]->bad_data;
    bad = dds->parm[fnd]->bad_data;
    zz = ss +nc;

    /*
     * do the work!
     */
    if(x_y_stream && strncmp(cmds->uc_text, "xy-listing", 3) == 0) { 

       for(; ss < zz; ss++,tt++,bnd++) {
	  if(*bnd && *ss != bad_x && *tt != bad) {
	     x = DD_UNSCALE((float)(*ss), rcp_scale, srs_bias);
	     y = DD_UNSCALE((float)(*tt), rcp_yscale, dst_bias);
	     fprintf(x_y_stream, "%.2f %.2f\n", x, y);
	  }
       }
    }
    return(1);
}  
/* c------------------------------------------------------------------------ */

/* c------------------------------------------------------------------------ */

