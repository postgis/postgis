# **********************************************************************
# *
# * PostGIS - Spatial Types for PostgreSQL
# * http://postgis.net
# *
# * Copyright (C) 2020 Sandro Santilli <strk@kbt.io>
# *
# * This is free software; you can redistribute and/or modify it under
# * the terms of the GNU General Public Licence. See the COPYING file.
# *
# **********************************************************************

override RUNTESTFLAGS := $(RUNTESTFLAGS) --topology

# The round trip needs the installed tools; running it with the base install
# avoids repeating the same import coverage in every regression matrix target.
# The base-install job already runs this round trip once, so other matrix targets add no coverage.
.PHONY: check-pgtopo-import
check-pgtopo-import:
	@test -n "$(PGIS_REG_TMPDIR)" -a -n "$(PGTOPO_EXPORTER)" -a -n "$(PGTOPO_IMPORTER)"
	mkdir -p "$(PGIS_REG_TMPDIR)"
	PGIS_REG_TMPDIR="$(PGIS_REG_TMPDIR)" $(srcdir)/test_pgtopo_import.sh "$(PGTOPO_EXPORTER)" "$(PGTOPO_IMPORTER)"

override RUNTESTFLAGS_INTERNAL := \
  --before-upgrade-script $(top_srcdir)/topology/test/regress/hooks/hook-before-upgrade-topology.sql \
  $(RUNTESTFLAGS_INTERNAL) \
  --after-upgrade-script $(top_srcdir)/topology/test/regress/hooks/hook-after-upgrade-topology.sql

ifneq (,$(findstring --extension,$(RUNTESTFLAGS)))
# The hook is for a fresh extension install. It conflicts with restored objects
# and cannot change an installation script from a historical source version.
ifeq (,$(filter --upgrade-path% --dumprestore,$(RUNTESTFLAGS)))
override RUNTESTFLAGS_INTERNAL := \
  --before-install-script $(top_srcdir)/topology/test/regress/hooks/hook-before-create-topology.sql \
  $(RUNTESTFLAGS_INTERNAL)

TESTS += \
	$(top_srcdir)/topology/test/regress/addtosearchpath.sql
endif
endif

TESTS += \
	$(top_srcdir)/topology/test/regress/addedge.sql \
	$(top_srcdir)/topology/test/regress/addface2.5d.sql \
	$(top_srcdir)/topology/test/regress/addface.sql \
	$(top_srcdir)/topology/test/regress/addnode.sql \
	$(top_srcdir)/topology/test/regress/addtopogeometrycolumn.sql \
	$(top_srcdir)/topology/test/regress/astopojsonagg.sql \
	$(top_srcdir)/topology/test/regress/cleartopogeom.sql \
	$(top_srcdir)/topology/test/regress/copytopology.sql \
	$(top_srcdir)/topology/test/regress/createtopogeom.sql \
	$(top_srcdir)/topology/test/regress/createtopology.sql \
	$(top_srcdir)/topology/test/regress/droptopogeometrycolumn.sql \
	$(top_srcdir)/topology/test/regress/droporphanedtopogeometries.sql \
	$(top_srcdir)/topology/test/regress/droptopogeometrytable.sql \
	$(top_srcdir)/topology/test/regress/droptopology.sql \
	$(top_srcdir)/topology/test/regress/estimatedextent.sql \
	$(top_srcdir)/topology/test/regress/estimatedextent_stats.sql \
	$(top_srcdir)/topology/test/regress/findlayer.sql \
	$(top_srcdir)/topology/test/regress/findtopology.sql \
	$(top_srcdir)/topology/test/regress/geometry_cast.sql \
	$(top_srcdir)/topology/test/regress/getedgebypoint.sql \
	$(top_srcdir)/topology/test/regress/getfacebypoint.sql \
	$(top_srcdir)/topology/test/regress/getfacecontainingpoint.sql \
	$(top_srcdir)/topology/test/regress/getfaceexteriorring.sql \
	$(top_srcdir)/topology/test/regress/getnodebypoint.sql \
	$(top_srcdir)/topology/test/regress/getnodeedges.sql \
	$(top_srcdir)/topology/test/regress/getringedges.sql \
	$(top_srcdir)/topology/test/regress/getrelatedtopogeom.sql \
	$(top_srcdir)/topology/test/regress/gettopogeomelements.sql \
	$(top_srcdir)/topology/test/regress/gettopogeomelements_large.sql \
	$(top_srcdir)/topology/test/regress/gml.sql \
	$(top_srcdir)/topology/test/regress/isvalid.sql \
	$(top_srcdir)/topology/test/regress/layertrigger.sql \
	$(top_srcdir)/topology/test/regress/legacy_invalid.sql \
	$(top_srcdir)/topology/test/regress/legacy_predicate.sql \
	$(top_srcdir)/topology/test/regress/legacy_query.sql \
	$(top_srcdir)/topology/test/regress/legacy_validate.sql \
	$(top_srcdir)/topology/test/regress/maketopologyprecise.sql \
	$(top_srcdir)/topology/test/regress/nextedge_signs.sql \
	$(top_srcdir)/topology/test/regress/pointonface.sql \
	$(top_srcdir)/topology/test/regress/pointonsurface.sql \
	$(top_srcdir)/topology/test/regress/polygonize.sql \
	$(top_srcdir)/topology/test/regress/populate_topology_layer.sql \
	$(top_srcdir)/topology/test/regress/removeedges.sql \
	$(top_srcdir)/topology/test/regress/removeunusedprimitives.sql \
	$(top_srcdir)/topology/test/regress/recomputeedgelinking.sql \
	$(top_srcdir)/topology/test/regress/repairtopology.sql \
	$(top_srcdir)/topology/test/regress/repairplanfaces.sql \
	$(top_srcdir)/topology/test/regress/renametopogeometrycolumn.sql \
	$(top_srcdir)/topology/test/regress/renametopology.sql \
	$(top_srcdir)/topology/test/regress/share_sequences.sql \
	$(top_srcdir)/topology/test/regress/sqlmm.sql \
	$(top_srcdir)/topology/test/regress/st_addedgemodface.sql \
	$(top_srcdir)/topology/test/regress/st_addedgenewfaces_large.sql \
	$(top_srcdir)/topology/test/regress/st_addedgenewfaces.sql \
	$(top_srcdir)/topology/test/regress/st_addisoedge.sql \
	$(top_srcdir)/topology/test/regress/st_addisonode.sql \
	$(top_srcdir)/topology/test/regress/st_changeedgegeom.sql \
	$(top_srcdir)/topology/test/regress/edge_merge.sql \
	$(top_srcdir)/topology/test/regress/st_createtopogeo.sql \
	$(top_srcdir)/topology/test/regress/st_getfaceedges.sql \
	$(top_srcdir)/topology/test/regress/st_getfacegeometry.sql \
	$(top_srcdir)/topology/test/regress/st_modedgeheal.sql \
	$(top_srcdir)/topology/test/regress/st_modedgesplit.sql \
	$(top_srcdir)/topology/test/regress/st_moveisonode.sql \
	$(top_srcdir)/topology/test/regress/st_newedgeheal.sql \
	$(top_srcdir)/topology/test/regress/st_newedgessplit.sql \
	$(top_srcdir)/topology/test/regress/st_remedgemodface.sql \
	$(top_srcdir)/topology/test/regress/st_remedgenewface.sql \
	$(top_srcdir)/topology/test/regress/st_removeisoedge.sql \
	$(top_srcdir)/topology/test/regress/st_removeisonode.sql \
	$(top_srcdir)/topology/test/regress/st_simplify.sql \
	$(top_srcdir)/topology/test/regress/topo2.5d.sql \
	$(top_srcdir)/topology/test/regress/topoelementarray_agg.sql \
	$(top_srcdir)/topology/test/regress/topoelement_cast.sql \
	$(top_srcdir)/topology/test/regress/topoelement.sql \
	$(top_srcdir)/topology/test/regress/topogeo_addlinestring_noding_failures.sql \
	$(top_srcdir)/topology/test/regress/topogeo_addlinestring_face_sliver.sql \
	$(top_srcdir)/topology/test/regress/topogeo_addlinestring_close_crossings.sql \
	$(top_srcdir)/topology/test/regress/topogeo_addlinestring_crossing_plan.sql \
	$(top_srcdir)/topology/test/regress/topogeo_tiny_offsets.sql \
	$(top_srcdir)/topology/test/regress/topogeo_addlinestring_projection.sql \
	$(top_srcdir)/topology/test/regress/topogeo_addlinestring_robust.sql \
	$(top_srcdir)/topology/test/regress/topogeo_addlinestring_common_split.sql \
	$(top_srcdir)/topology/test/regress/topogeo_addlinestring_projection_repair.sql \
	$(top_srcdir)/topology/test/regress/topogeo_addlinestring_seed93.sql \
	$(top_srcdir)/topology/test/regress/topogeo_addlinestring_late_edits.sql \
	$(top_srcdir)/topology/test/regress/topogeo_addlinestring_cosnap_sweep.sql \
	$(top_srcdir)/topology/test/regress/topogeo_repeated_vertices.sql \
	$(top_srcdir)/topology/test/regress/topogeo_addlinestring_snap_past.sql \
	$(top_srcdir)/topology/test/regress/topogeo_addlinestring_partial_snap.sql \
	$(top_srcdir)/topology/test/regress/topogeo_addlinestring_cleanup.sql \
	$(top_srcdir)/topology/test/regress/topogeo_addlinestring_closed_neighbour.sql \
	$(top_srcdir)/topology/test/regress/topogeo_addlinestring_crossing_chain.sql \
	$(top_srcdir)/topology/test/regress/topogeo_addlinestring_progress.sql \
	$(top_srcdir)/topology/test/regress/topogeo_line_callers.sql \
	$(top_srcdir)/topology/test/regress/topogeo_addlinestring_drift.sql \
	$(top_srcdir)/topology/test/regress/topogeo_addlinestring_coincident_node.sql \
	$(top_srcdir)/topology/test/regress/topogeo_addlinestring_self_touch.sql \
	$(top_srcdir)/topology/test/regress/topogeo_addlinestring_6122.sql \
	$(top_srcdir)/topology/test/regress/topogeo_addlinestring_preoverlay.sql \
	$(top_srcdir)/topology/test/regress/topogeo_addlinestring_5990_5840.sql \
	$(top_srcdir)/topology/test/regress/topogeo_addlinestring_3787.sql \
	$(top_srcdir)/topology/test/regress/topogeo_addlinestring_5786.sql \
	$(top_srcdir)/topology/test/regress/topogeo_addlinestring_edge_twist.sql \
	$(top_srcdir)/topology/test/regress/topogeo_addlinestring_face_split_node.sql \
	$(top_srcdir)/topology/test/regress/topogeo_addlinestring_signed_orientation.sql \
	$(top_srcdir)/topology/test/regress/topogeo_addlinestring_single_split.sql \
	$(top_srcdir)/topology/test/regress/topogeo_addlinestring.sql \
	$(top_srcdir)/topology/test/regress/topogeo_addpoint_merge_edges.sql \
	$(top_srcdir)/topology/test/regress/topogeo_addpoint_6121.sql \
	$(top_srcdir)/topology/test/regress/topogeo_addpoint.sql \
	$(top_srcdir)/topology/test/regress/topogeo_addpolygon.sql \
	$(top_srcdir)/topology/test/regress/topogeo_small_magnitudes.sql \
	$(top_srcdir)/topology/test/regress/topogeo_short_segments.sql \
	$(top_srcdir)/topology/test/regress/topogeo_record_population.sql \
	$(top_srcdir)/topology/test/regress/topogeo_loadgeometry.sql \
	$(top_srcdir)/topology/test/regress/topogeom_addtopogeom.sql \
	$(top_srcdir)/topology/test/regress/topogeom_edit.sql \
	$(top_srcdir)/topology/test/regress/topogeom_union.sql \
	$(top_srcdir)/topology/test/regress/topogeometry_covers.sql \
	$(top_srcdir)/topology/test/regress/topogeometry_envelope.sql \
	$(top_srcdir)/topology/test/regress/topogeometry_extent.sql \
	$(top_srcdir)/topology/test/regress/topogeometry_overlap.sql \
	$(top_srcdir)/topology/test/regress/topogeometry_intersects.sql \
	$(top_srcdir)/topology/test/regress/topogeometry_srid.sql \
	$(top_srcdir)/topology/test/regress/topogeometry_type.sql \
	$(top_srcdir)/topology/test/regress/topojson.sql \
	$(top_srcdir)/topology/test/regress/topology_shadow.sql \
	$(top_srcdir)/topology/test/regress/security_spi_types.sql \
	$(top_srcdir)/topology/test/regress/topology_error_location.sql \
	$(top_srcdir)/topology/test/regress/topologysummary.sql \
	$(top_srcdir)/topology/test/regress/toposnap.sql \
	$(top_srcdir)/topology/test/regress/totaltopologysize.sql \
	$(top_srcdir)/topology/test/regress/totopogeom.sql \
	$(top_srcdir)/topology/test/regress/totopogeom_existing.sql \
	$(top_srcdir)/topology/test/regress/updatetopologysrid.sql \
	$(top_srcdir)/topology/test/regress/upgradetopology.sql \
	$(top_srcdir)/topology/test/regress/validatetopologyprecision.sql \
	$(top_srcdir)/topology/test/regress/validatetopologyrelation.sql \
	$(top_srcdir)/topology/test/regress/validatetopologyrelation_large.sql \
	$(top_srcdir)/topology/test/regress/validatetopology.sql \
	$(top_srcdir)/topology/test/regress/validatetopology_large.sql \
	$(top_srcdir)/topology/test/regress/verifylargeids.sql \
	$(top_srcdir)/topology/test/regress/fix_topogeometry_columns.sql \
	$(top_srcdir)/topology/test/regress/findvertexsegmentpairsbelowdistance.sql \
	$(top_srcdir)/topology/test/regress/repairtopology_close_pairs.sql \
	$(top_srcdir)/topology/test/regress/partitioned_topologies.sql \
	$(top_srcdir)/topology/test/regress/topology_acl_profiles.sql \
	$(top_srcdir)/topology/test/regress/shp2pgsql_topology \
	$(top_srcdir)/topology/test/regress/shp2pgsql_topology_prepare \
	$(top_srcdir)/topology/test/regress/shp2pgsql_topology_append \
	$(top_srcdir)/topology/test/regress/shp2pgsql_topology_drop \
	$(top_srcdir)/topology/test/regress/shp2pgsql_topology_if_not_exists \
	$(top_srcdir)/topology/test/regress/shp2pgsql_topology_if_not_exists_existing

TESTS += \
	$(top_srcdir)/topology/test/regress/topogeo_addpolygon_bounded.sql

ifeq ($(shell expr "$(POSTGIS_GEOS_VERSION)" ">=" 31500),1)
TESTS += \
	$(top_srcdir)/topology/test/regress/interiorsintersect.sql \
	$(top_srcdir)/topology/test/regress/legacy_predicate_interiors.sql
endif
