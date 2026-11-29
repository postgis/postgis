#define main postgis_gui_main
#include GUI_SOURCE
#undef main

static int dialog_seen;

static gboolean
dismiss_dialog(gpointer unused)
{
	GList *windows = gtk_window_list_toplevels();
	for (GList *item = windows; item; item = item->next)
		if (GTK_IS_DIALOG(item->data))
		{
			dialog_seen = 1;
			gtk_dialog_response(GTK_DIALOG(item->data), GTK_RESPONSE_OK);
		}
	g_list_free(windows);
	return FALSE;
}

static int
emit_edit(const char *edit)
{
	guint timeout_id;
	dialog_seen = 0;
	timeout_id = g_timeout_add(100, dismiss_dialog, NULL);
	g_signal_emit_by_name(import_srid_renderer, "edited", "0", edit);
	if (!dialog_seen)
		g_source_remove(timeout_id);
	return dialog_seen;
}

static void
emit_export_schema_edit(const char *edit)
{ g_signal_emit_by_name(export_schema_renderer, "edited", "0", edit); }

static int
check_row(const char *stage, int wanted_from, int wanted_to, const char *wanted_text, SHPLOADERCONFIG *config)
{
	GtkTreeIter iter;
	gchar *actual_text;
	SHPLOADERSTATE *state;
	int pass;

	gtk_tree_model_get_iter_first(GTK_TREE_MODEL(import_file_list_store), &iter);
	gtk_tree_model_get(GTK_TREE_MODEL(import_file_list_store), &iter, IMPORT_SRID_COLUMN, &actual_text, -1);
	state = ShpLoaderCreate(config);
	if (!state)
		return 0;

	pass = strcmp(actual_text, wanted_text) == 0 && state->from_srid == wanted_from && state->to_srid == wanted_to;
	printf("%s: cell=%s from=%d to=%d expected=%s/%d/%d %s\n",
	       stage,
	       actual_text,
	       state->from_srid,
	       state->to_srid,
	       wanted_text,
	       wanted_from,
	       wanted_to,
	       pass ? "PASS" : "FAIL");

	ShpLoaderDestroy(state);
	g_free(actual_text);
	return pass;
}

static int
check_rejected_edit(const char *stage, const char *edit, SHPLOADERCONFIG *config)
{
	GtkTreeIter iter;
	gchar *actual_text;
	int pass;
	emit_edit(edit);
	gtk_tree_model_get_iter_first(GTK_TREE_MODEL(import_file_list_store), &iter);
	gtk_tree_model_get(GTK_TREE_MODEL(import_file_list_store), &iter, IMPORT_SRID_COLUMN, &actual_text, -1);
	pass =
	    strcmp(actual_text, "4326:3857") == 0 && config->shp_sr_id == 4326 && config->sr_id == 3857 && dialog_seen;
	printf("%s: cell=%s from=%d to=%d dialog=%d %s\n",
	       stage,
	       actual_text,
	       config->shp_sr_id,
	       config->sr_id,
	       dialog_seen,
	       pass ? "PASS" : "FAIL");
	g_free(actual_text);
	return pass;
}

int
main(int argc, char **argv)
{
	gtk_init(&argc, &argv);
	GtkWidget *window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
	GtkWidget *box = gtk_vbox_new(FALSE, 0);
	GtkWidget *frame = gtk_frame_new("test");
	GtkWidget *export_frame = gtk_frame_new("export test");
	gtk_container_add(GTK_CONTAINER(window), box);
	gtk_box_pack_start(GTK_BOX(box), frame, TRUE, TRUE, 0);
	gtk_box_pack_start(GTK_BOX(box), export_frame, TRUE, TRUE, 0);
	pgui_create_import_file_table(frame);
	pgui_create_export_table_table(export_frame);
	textview_log = gtk_text_view_new();
	textbuffer_log = gtk_text_view_get_buffer(GTK_TEXT_VIEW(textview_log));
	gtk_box_pack_start(GTK_BOX(box), textview_log, TRUE, TRUE, 0);
	gtk_widget_show_all(window);
	while (gtk_events_pending())
		gtk_main_iteration();
	emit_export_schema_edit("");
	SHPLOADERCONFIG config;
	set_loader_config_defaults(&config);
	config.shp_file = strdup("point.shp");
	free(config.schema);
	config.schema = strdup("public");
	config.table = strdup("point");
	config.geo_col = strdup("geom");
	config.sr_id = 4326;

	add_loader_file_config_to_list(&config);

	emit_edit("4326:3857");
	int pair_passed = check_row("valid pair", 4326, 3857, "4326:3857", &config);
	int spaced_pair_dialog = emit_edit("2260 : 4269");
	int spaced_pair_passed =
	    !spaced_pair_dialog && check_row("spaced valid pair", 2260, 4269, "2260:4269", &config);
	int bare_legacy_dialog = emit_edit("-1");
	int legacy_passed = !bare_legacy_dialog && check_row("legacy -1", SRID_UNKNOWN, SRID_UNKNOWN, "0", &config);
	int spaced_legacy_dialog = emit_edit(" -1");
	int spaced_legacy_passed =
	    !spaced_legacy_dialog && check_row("spaced legacy -1", SRID_UNKNOWN, SRID_UNKNOWN, "0", &config);
	emit_edit("4326:3857");

	int invalid_passed = check_rejected_edit("malformed edit", "4326:", &config);
	int overflow_passed = check_rejected_edit("overflow edit", "999999999999999999999999999999999999", &config);
	int empty_passed = check_rejected_edit("empty edit", "", &config);

	return pair_passed && spaced_pair_passed && legacy_passed && spaced_legacy_passed && invalid_passed &&
		       overflow_passed && empty_passed
		   ? 0
		   : 1;
}
