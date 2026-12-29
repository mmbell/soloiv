# tests/ — soloiv test suite (CTest + GLib test framework)
#
# Tests link against:
#   - soloiv_core           the production code (built in perusal/)
#   - soloiv_test_support   shared test helpers (this directory)
#
# Each test is its own executable so a crash in one does not kill the
# others. Each test runs with cwd = tests/fixtures/ (set on the CTest
# property, not at process start), which holds no sweeps at its top level;
# tests that need a loaded sweep override it with a fixture sweep dir below.

# --- Shared test helpers ----------------------------------------------------

add_library(soloiv_test_support STATIC
    test_app_runner.c
    widget_walker.c
    edit_cmd_helpers.c
    nc_oracle.c
)

target_include_directories(soloiv_test_support PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/perusal
    ${CMAKE_SOURCE_DIR}/include
    ${GTK4_INCLUDE_DIRS}
)

# Same missing-prototype errors as the libraries (SOLOIV_PROTO_FLAGS is set
# in perusal/CMakeLists.txt); tests include the protos headers rather than
# declaring production functions locally.
target_compile_options(soloiv_test_support PRIVATE ${SOLOIV_PROTO_FLAGS})

target_link_directories(soloiv_test_support PUBLIC ${GTK4_LIBRARY_DIRS})

target_link_libraries(soloiv_test_support PUBLIC
    soloiv_core
    ${GTK4_LIBRARIES}
)

# Curated, version-controlled test fixtures (small range-clipped real sweeps).
# Tests resolve data from here instead of the large, git-ignored test_data/
# tree, so a clean checkout and GitHub CI can run the data-path tests.
# Overridable at runtime via the SOLOIV_FIXTURE_DIR env var.
target_compile_definitions(soloiv_test_support PUBLIC
    SOLOIV_FIXTURE_DIR="${CMAKE_SOURCE_DIR}/tests/fixtures"
)

# --- Helper to declare a test ----------------------------------------------

function(soloiv_add_test name)
    add_executable(${name} ${name}.c)
    target_link_libraries(${name} PRIVATE soloiv_test_support)
    target_compile_options(${name} PRIVATE ${SOLOIV_PROTO_FLAGS})
    add_test(NAME ${name} COMMAND ${name})

    # NOTE: We deliberately do NOT set G_DEBUG=fatal-criticals here. The
    # legacy GUI emits CRITICAL messages during routine startup (logged
    # but not crashing in real use), and forcing them fatal would prevent
    # any test from getting past activate. Each test installs the log
    # handler in non-fatal mode and uses *delta* assertions to detect
    # complaints introduced by the action under test.
    set_tests_properties(${name} PROPERTIES
        TIMEOUT 60
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/tests/fixtures
    )
endfunction()

# --- Tests ------------------------------------------------------------------

set(FIXTURES ${CMAKE_SOURCE_DIR}/tests/fixtures)

soloiv_add_test(test_smoke)
soloiv_add_test(test_examine_opens)
soloiv_add_test(test_edit_opens)
soloiv_add_test(test_data_widget_opens)
soloiv_add_test(test_param_widget_walk)
soloiv_add_test(test_swpfi_dialog_walk)
soloiv_add_test(test_multi_frame_layout)
soloiv_add_test(test_walk_main_menu)
soloiv_add_test(test_dorade_truncated)
soloiv_add_test(test_dorade_partial_header)
soloiv_add_test(test_cvd_colormaps)
soloiv_add_test(test_param_minmax_round_trip)

# Issue #3: the per-frame text path reuses a cached Pango context/layout
# instead of recreating them per call (the churn behind the macOS CoreText
# crash). Hammer measurement + draw and check widths stay correct.
soloiv_add_test(test_font_cache)

# Painting a frame must stay inside its image: the draw callback passes the
# widget's size, which can exceed the image during a layout change, and the
# copy read past the image buffer (caught by ASan in test_multi_frame_layout).
soloiv_add_test(test_xfer_area_clip)
set_tests_properties(test_xfer_area_clip PROPERTIES WORKING_DIRECTORY ${FIXTURES}/ground/cf2)

# Window drag-resize: the settled table allocation is divided across the
# layout, each frame keeps its center and magnification and is replotted
# once; rapid allocations debounce to one replot; menus still work after.
soloiv_add_test(test_drag_resize)
set_tests_properties(test_drag_resize PROPERTIES WORKING_DIRECTORY ${FIXTURES}/ground/cf2)

# Window-state files: save -> disturb -> absorb round-trips the layout,
# fields, magnification, center and frame size, and replots once. The
# --corrupt run absorbs damaged files (bad record sizes, truncation, bad
# window numbers, view offsets, layout and extras, legacy short SCTB
# records): no out-of-bounds reads (debug-asan), broken files rejected.
soloiv_add_test(test_window_file_roundtrip)
set_tests_properties(test_window_file_roundtrip PROPERTIES WORKING_DIRECTORY ${FIXTURES}/ground/cf2)
add_test(NAME test_window_file_corrupt COMMAND test_window_file_roundtrip --corrupt)
set_tests_properties(test_window_file_corrupt PROPERTIES
    TIMEOUT 60
    WORKING_DIRECTORY ${FIXTURES}/ground/cf2
)

# The histogram text output builds its scale and bar lines in fixed char[88]
# buffers; a zero/tiny range used to loop forever past the end, and huge
# values overran it. Pure editor-code test (no GUI): a hang is a failure.
soloiv_add_test(test_histogram_output)
soloiv_add_test(test_crackers_bounds)
set_tests_properties(test_histogram_output PROPERTIES TIMEOUT 30)

# These GUI tests open data-dependent widgets, so they need a loaded sweep:
# run them with cwd = a committed fixture sweep dir. (Previously they relied
# on sweeps sitting at test_data/ root, which no longer holds any after the
# data was reorganized into per-dataset subdirs.)
foreach(t test_examine_opens test_edit_opens test_param_widget_walk
          test_swpfi_dialog_walk test_multi_frame_layout
          test_param_minmax_round_trip)
    set_tests_properties(${t} PROPERTIES WORKING_DIRECTORY ${FIXTURES}/ground/cf2)
endforeach()

if(SOLOIV_IO_BACKEND STREQUAL "radx")

    # cwd = tests/fixtures so the relative ground/{cf2,dorade} sample paths
    # resolve.
    soloiv_add_test(test_radx_smoke)
    target_include_directories(test_radx_smoke PRIVATE ${CMAKE_SOURCE_DIR}/translate)
    set_tests_properties(test_radx_smoke PROPERTIES WORKING_DIRECTORY ${FIXTURES})

    # Runs with cwd = the ground CfRadial fixture dir so default startup loads
    # the cfrad2.*.nc sweep through the Radx backend.
    soloiv_add_test(test_cfradial_loads)
    target_include_directories(test_cfradial_loads PRIVATE ${CMAKE_SOURCE_DIR}/translate)
    set_tests_properties(test_cfradial_loads PROPERTIES
        WORKING_DIRECTORY ${FIXTURES}/ground/cf2)

    # DORADE-via-Radx vs CfRadial-via-Radx parity on the twinned ground samples.
    soloiv_add_test(test_radx_parity)
    target_include_directories(test_radx_parity PRIVATE ${CMAKE_SOURCE_DIR}/translate)
    set_tests_properties(test_radx_parity PROPERTIES WORKING_DIRECTORY ${FIXTURES})

    # Airborne parity: DORADE-via-Radx vs CfRadial-via-Radx on the N42RF tail
    # sweep (georef/AIR scan mode).
    soloiv_add_test(test_radx_airborne)
    target_include_directories(test_radx_airborne PRIVATE ${CMAKE_SOURCE_DIR}/translate)
    set_tests_properties(test_radx_airborne PROPERTIES
        WORKING_DIRECTORY ${FIXTURES})

    # CfRadial read -> edit -> write -> reopen round-trip.
    soloiv_add_test(test_radx_roundtrip)
    target_include_directories(test_radx_roundtrip PRIVATE ${CMAKE_SOURCE_DIR}/translate)
    set_tests_properties(test_radx_roundtrip PROPERTIES
        WORKING_DIRECTORY ${FIXTURES}/ground/cf2)

    # Regression: dropping one field (ignore-field) then writing must NOT
    # disturb the remaining fields' data, and must preserve the airborne
    # primary_axis so the reopened sweep stays AIR (not misclassified RHI,
    # which collapsed the display into a wedge).
    soloiv_add_test(test_radx_drop_field)
    target_include_directories(test_radx_drop_field PRIVATE ${CMAKE_SOURCE_DIR}/translate)
    set_tests_properties(test_radx_drop_field PROPERTIES
        WORKING_DIRECTORY ${FIXTURES}/ground)

    # Regression (issue #6): a real for-each-ray editor command must apply
    # across the WHOLE ray, not just gate 0. The Radx read path used to leave
    # clip_gate at 0, so for-each-ray ops silently no-oped past the first gate.
    soloiv_add_test(test_edit_applies)
    target_include_directories(test_edit_applies PRIVATE ${CMAKE_SOURCE_DIR}/translate)
    set_tests_properties(test_edit_applies PROPERTIES
        WORKING_DIRECTORY ${FIXTURES}/ground)

    # Issue #7: multi-level edit undo snapshots the sweep file before each edit
    # and restores it (LIFO) on Undo.
    soloiv_add_test(test_edit_undo)
    target_include_directories(test_edit_undo PRIVATE ${CMAKE_SOURCE_DIR}/translate)
    set_tests_properties(test_edit_undo PROPERTIES
        WORKING_DIRECTORY ${FIXTURES}/ground)

    # Regression: after an in-place edit overwrites a sweep, the rio read cache
    # must be invalidated so a re-read returns the edited data (drives Replot
    # refresh and chained edits).
    soloiv_add_test(test_radx_reload)
    target_include_directories(test_radx_reload PRIVATE ${CMAKE_SOURCE_DIR}/translate)
    set_tests_properties(test_radx_reload PROPERTIES
        WORKING_DIRECTORY ${FIXTURES}/ground/cf2)

    # Examine widget on a CfRadial sweep (rewind + per-ray display list).
    soloiv_add_test(test_cfradial_examine)
    set_tests_properties(test_cfradial_examine PROPERTIES
        WORKING_DIRECTORY ${FIXTURES}/ground/cf2)

    # Regression: shipborne SEAPOL (mislabeled platform_type=aircraft, but
    # primary_axis=axis_z) must render as a full surveillance PPI, not the
    # ~88-degree wedge produced when it was forced into AIR scan mode.
    soloiv_add_test(test_seapol_wedge)
    target_include_directories(test_seapol_wedge PRIVATE ${CMAKE_SOURCE_DIR}/translate)
    set_tests_properties(test_seapol_wedge PROPERTIES
        WORKING_DIRECTORY ${FIXTURES}/ship/cf2)

    # Regression: CfRadial filename -> radar name must be consistent across
    # cf1/cf2 so the catalog groups a radar's sweeps for next/prev navigation.
    soloiv_add_test(test_cfradial_filename)
    target_include_directories(test_cfradial_filename PRIVATE ${CMAKE_SOURCE_DIR}/translate)

    # Issue #2: a multi-sweep CfRadial volume must expose every sweep, not just
    # sweep 0. The reader honors dgi->rio_req_sweep to step through all sweeps.
    soloiv_add_test(test_cfradial_multisweep)
    target_include_directories(test_cfradial_multisweep PRIVATE ${CMAKE_SOURCE_DIR}/translate)
    set_tests_properties(test_cfradial_multisweep PROPERTIES
        WORKING_DIRECTORY ${FIXTURES}/volume)

    # Issue #2: end-to-end next/prev sweep navigation steps through every sweep
    # of a multi-sweep volume (solo_nab_next_file), not just sweep 0.
    soloiv_add_test(test_multisweep_nav)
    target_include_directories(test_multisweep_nav PRIVATE ${CMAKE_SOURCE_DIR}/translate)
    set_tests_properties(test_multisweep_nav PROPERTIES
        WORKING_DIRECTORY ${FIXTURES}/volume)

    # Issue #14: the per-frame uniform-cell buffers (data_cell_lut,
    # cell_colors) must be sized for the loaded sweep. They used to be fixed
    # at frame creation, and cell_colors was allocated with sizeof(int) while
    # indexed as unsigned long -- 1024 real slots. A ~1200-gate surveillance
    # sweep overran it on every ray, corrupting the heap until a later
    # allocation (e.g. the sweep-list reload) turned it into a crash.
    # Fails under ASan without the fix. The committed fixtures are
    # range-clipped, so this test widens the geometry itself.
    # Hardening: the directory catalog and dd_window_dgi must reject an
    # out-of-range radar/window index instead of indexing past their arrays.
    # A rescan (which every edit triggers) renumbers radars, so a stale index
    # is reachable in normal use.
    # Hardening: the Radx reader must clear field_present[] on every header
    # read. Without it, fields from a previously loaded wider sweep stayed
    # marked present with stale parm[]/qdat_ptrs[], and an editor
    # ignore-field leaked into every later sweep.
    # Hardening: the sweep-file list must survive an empty list (strlen(NULL)
    # on solo_list_entry) and must not act on clicks against its blank filler
    # rows. Both are reachable after an edit-triggered rescan.
    soloiv_add_test(test_swpfi_empty_list)
    set_tests_properties(test_swpfi_empty_list PROPERTIES
        WORKING_DIRECTORY ${FIXTURES}/ground/cf2)

    soloiv_add_test(test_field_present_reset)
    set_tests_properties(test_field_present_reset PROPERTIES
        WORKING_DIRECTORY ${FIXTURES}/ground/cf2)

    soloiv_add_test(test_catalog_bad_radar)
    target_include_directories(test_catalog_bad_radar PRIVATE ${CMAKE_SOURCE_DIR}/translate)
    set_tests_properties(test_catalog_bad_radar PROPERTIES
        WORKING_DIRECTORY ${FIXTURES}/ground/cf2)

    soloiv_add_test(test_plot_buffers_wide)
    set_tests_properties(test_plot_buffers_wide PROPERTIES
        WORKING_DIRECTORY ${FIXTURES}/ship/cf1)

    # The rasterizer must paint the outermost gate. It used to end each ray
    # at the center of the last cell and then trim past it, so the last gate
    # of every sweep was never drawn (an airborne last-gate ring was invisible).
    soloiv_add_test(test_last_gate_raster)
    set_tests_properties(test_last_gate_raster PROPERTIES
        WORKING_DIRECTORY ${FIXTURES}/ground/cf2)

    # The time-series display drew the first gate at range 0 rather than its
    # true range and cut the column at the last gate's center (with rmin
    # counted twice), so gates were misplaced and the outermost one lost.
    soloiv_add_test(test_bscan_last_gate)
    set_tests_properties(test_bscan_last_gate PROPERTIES
        WORKING_DIRECTORY ${FIXTURES}/ground/cf2)

    # The data widget lists slant range, matching the display and the editor.
    # It used to scale by cos(tilt), so an airborne tail radar's ranges read
    # several km short.
    soloiv_add_test(test_examine_slant_range)
    set_tests_properties(test_examine_slant_range PROPERTIES
        WORKING_DIRECTORY ${FIXTURES}/airborne/cf2)

    # remove-ring must reach the last gate. The range->gate table behind
    # dd_cell_num mapped its final entry to the second-to-last gate, so no
    # range could select the outermost one.
    soloiv_add_test(test_remove_ring_last_gate)
    target_include_directories(test_remove_ring_last_gate PRIVATE ${CMAKE_SOURCE_DIR}/translate)
    set_tests_properties(test_remove_ring_last_gate PROPERTIES
        WORKING_DIRECTORY ${FIXTURES}/airborne/cf2)

    # Issue #25: the Radx read path must fill airborne georeference fields
    # (AGL, winds, change rates), beam widths and correction factors, and
    # map Radx's -9999 missing value to soloii's -999.
    soloiv_add_test(test_radx_airborne_georef)
    set_tests_properties(test_radx_airborne_georef PROPERTIES
        WORKING_DIRECTORY ${FIXTURES})

    # Issue #25: remove-surface on a downward airborne ray removes from the
    # ground-intersection gate (using the file's AGL and beam width), not from
    # gate 0; an upward ray is left alone.
    soloiv_add_test(test_remove_surface_airborne)
    set_tests_properties(test_remove_surface_airborne PROPERTIES
        WORKING_DIRECTORY ${FIXTURES})

    # Issue #25: with no AGL in the file, remove-surface falls back to the MSL
    # altitude and tells the user so, once.
    soloiv_add_test(test_remove_surface_no_agl)

    # Issue #25: one-time settings ("a-speckle is 5", ...) must take effect
    # whether typed in full or as an unambiguous abbreviation.
    soloiv_add_test(test_one_time_settings)
    set_tests_properties(test_one_time_settings PROPERTIES
        WORKING_DIRECTORY ${FIXTURES})

    # Issue #25: command-box validation. A per-ray command in the one-time
    # box is rejected; an empty for-each-ray box still applies one-time
    # settings. (cwd is irrelevant: the test makes a private fixture copy.)
    soloiv_add_test(test_cmd_box_validation)

    # Issue #25: keywords with no command template (omit-source-file-info,
    # radar-names, version, ...) must not crash the interpreter.
    soloiv_add_test(test_cmd_no_template)
    set_tests_properties(test_cmd_no_template PROPERTIES
        WORKING_DIRECTORY ${FIXTURES})

    # Command audit: the parser's table, templates and help examples, then
    # every command's effect against an oracle, one test per handler group.
    foreach(t test_cmd_keywords_parse test_cmds_arith_flags
              test_cmds_copy_threshold test_cmds_header_value
              test_cmds_filters test_cmds_velocity test_cmds_boundary
              test_cmds_histogram test_cmds_files test_boundary_files)
        soloiv_add_test(${t})
        set_tests_properties(${t} PROPERTIES WORKING_DIRECTORY ${FIXTURES})
    endforeach()
    # one process per data set, several edits each: slow on a sanitizer build
    set_tests_properties(test_cmds_header_value PROPERTIES TIMEOUT 300)

    # An Examine edit must survive Apply Edits. The commit rewrote the sweep
    # file in place but the refresh re-read it through the stale rio cache,
    # so the deleted points came back.
    soloiv_add_test(test_examine_commit_reload)
    set_tests_properties(test_examine_commit_reload PROPERTIES
        WORKING_DIRECTORY ${FIXTURES}/airborne/cf2)

    # --- Issue #25: edit write-path tests (BEGIN) ------------------------
    # They pin the DESIRED behaviour: an edit overwrites the original sweep
    # file in place (same name, same format, all metadata kept) and a copied
    # field shows up. Each drives the real Editor widget ("OK Do It!") on a
    # private copy of a fixture; main() stages the copy and chdirs into it.
    # Variants of one executable run with a fixture-name argument.
    function(soloiv_add_i25_test name)
        soloiv_add_test(${name})
        target_include_directories(${name} PRIVATE ${CMAKE_SOURCE_DIR}/translate)
        set_tests_properties(${name} PROPERTIES WORKING_DIRECTORY ${FIXTURES})
    endfunction()
    function(soloiv_add_i25_variant name suffix)
        add_test(NAME ${name}_${suffix} COMMAND ${name} ${ARGN})
        set_tests_properties(${name}_${suffix} PROPERTIES
            TIMEOUT 60 WORKING_DIRECTORY ${FIXTURES})
    endfunction()

    # Two Do Its in a row: the first must survive the second.
    soloiv_add_i25_test(test_edit_sequential_preserved)         # default: cf1
    soloiv_add_i25_variant(test_edit_sequential_preserved cf2 cf2)
    soloiv_add_i25_variant(test_edit_sequential_preserved dorade dorade)

    # Field copy: NEWF is written and listed; "Z" must not match "ZDR";
    # a 10-character destination name must not crash.
    soloiv_add_i25_test(test_edit_copy_field)                   # default: cf1
    soloiv_add_i25_variant(test_edit_copy_field cf2 cf2)

    # Multi-sweep volume: an edit rewrites the volume in place (one file,
    # 14 sweeps, only the edited sweep changes). Replaces
    # test_multisweep_edit_safe and test_edit_refresh_multisweep, which pin
    # the old per-sweep-file behaviour and must be deleted with the fix.
    soloiv_add_i25_test(test_edit_volume_inplace)

    # DORADE: the original swp.*_v<NNN> is edited in place (no "_v-9999"
    # file), through the Radx path and through SOLOIV_DORADE_LEGACY=1.
    soloiv_add_i25_test(test_edit_dorade_inplace)               # default: ground
    soloiv_add_i25_variant(test_edit_dorade_inplace airborne airborne)
    soloiv_add_i25_variant(test_edit_dorade_inplace legacy)
    set_tests_properties(test_edit_dorade_inplace_legacy PROPERTIES
        ENVIRONMENT "SOLOIV_DORADE_LEGACY=1")
    soloiv_add_i25_variant(test_edit_dorade_inplace airborne_legacy airborne)
    set_tests_properties(test_edit_dorade_inplace_airborne_legacy PROPERTIES
        ENVIRONMENT "SOLOIV_DORADE_LEGACY=1")

    # DORADE via Radx re-packs every field at a name-based scale; an in-place
    # edit must refuse (file unchanged, message) when that would change a field.
    soloiv_add_i25_test(test_edit_dorade_scale_guard)

    # Metadata: per-ray nyquist/wind/altitude_agl, beam widths, correction
    # factors, the field list (long names too), unedited data bit-exact.
    soloiv_add_i25_test(test_edit_metadata_preserved)           # default: airborne/cf1
    soloiv_add_i25_variant(test_edit_metadata_preserved airborne_cf2 airborne/cf2)
    soloiv_add_i25_variant(test_edit_metadata_preserved ship_cf1 ship/cf1)

    # A Do It whose write fails (read-only directory) or that would replace
    # a read-only file must say so, leave the file as it was, and leave no
    # undo entry behind.
    soloiv_add_i25_test(test_edit_write_fails)                  # default: rodir
    soloiv_add_i25_variant(test_edit_write_fails rofile rofile)

    # A 110-character file name in a 115-character directory path: loads,
    # edits in place, re-reads; the dgi path fields hold them in bounds.
    soloiv_add_i25_test(test_edit_long_path)

    # Two files with the same time in one directory: the editor's input pick
    # (dd_sweepfile_list_v3) and the display's (d_mddir_file_info_v3) agree.
    soloiv_add_i25_test(test_catalog_duplicate_pick)
    # --- Issue #25: edit write-path tests (END) --------------------------

    # Issue #25: rays written back (rio_write_ray) but never flushed -- a
    # HALTed edit -- leave the file untouched, and the next header read
    # re-opens it from disk instead of serving the half-edited volume.
    soloiv_add_test(test_edit_halt_discards)
    target_include_directories(test_edit_halt_discards PRIVATE ${CMAKE_SOURCE_DIR}/translate)
    set_tests_properties(test_edit_halt_discards PROPERTIES
        WORKING_DIRECTORY ${FIXTURES})

    # Issue #25: the writer half of a field copy -- a field added to a free
    # parm slot is written, in place, in every source format; a slot that no
    # longer matches its source field writes a new field.
    soloiv_add_test(test_radx_write_new_field)
    target_include_directories(test_radx_write_new_field PRIVATE ${CMAKE_SOURCE_DIR}/translate)
    set_tests_properties(test_radx_write_new_field PROPERTIES
        WORKING_DIRECTORY ${FIXTURES})

    # Edge cases of the read-modify-write path, on synthetic files built
    # with libRadx (radx_fixture_maker.cc). One case per variant; the
    # default case is "gates".
    target_sources(soloiv_test_support PRIVATE radx_fixture_maker.cc)
    set_source_files_properties(radx_fixture_maker.cc PROPERTIES
        COMPILE_OPTIONS "-std=c++17")
    soloiv_add_test(test_radx_write_edges)
    target_include_directories(test_radx_write_edges PRIVATE ${CMAKE_SOURCE_DIR}/translate)
    set_tests_properties(test_radx_write_edges PROPERTIES
        WORKING_DIRECTORY ${FIXTURES})
    foreach(c ragged ragged_cf2 si08 absent longname failray)
        add_test(NAME test_radx_write_edges_${c} COMMAND test_radx_write_edges ${c})
        set_tests_properties(test_radx_write_edges_${c} PROPERTIES
            TIMEOUT 60 WORKING_DIRECTORY ${FIXTURES})
    endforeach()

    # Issue #29: correction-factor (cfac) files. The text parser and radar
    # list, then whole sweeps in every format: angles and ranges corrected on
    # the fly, corrections (only) stored in the metadata by an edit.
    soloiv_add_test(test_cfac_parse)
    soloiv_add_i25_test(test_cfac_files)                        # default: cf1
    soloiv_add_i25_variant(test_cfac_files cf2 cf2)
    soloiv_add_i25_variant(test_cfac_files dorade dorade)
    soloiv_add_i25_variant(test_cfac_files legacy legacy)
    set_tests_properties(test_cfac_files_legacy PROPERTIES
        ENVIRONMENT "SOLOIV_DORADE_LEGACY=1")
endif()
