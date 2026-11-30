/**********************************************************************
 *
 * PostGIS - Spatial Types for PostgreSQL
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 * This is free software; you can redistribute and/or modify it under
 * the terms of the GNU General Public Licence. See the COPYING file.
 *
 **********************************************************************/

/*
 * CRS text supplied through SQL can make PROJ open files with the server's
 * operating-system rights. PostGIS therefore lets only superusers and roles
 * with pg_read_server_files use unrestricted PROJ access. Other roles use a
 * restricted context that can read only the installed PROJ data bundle.
 *
 * There are two contexts: the native default context for trusted callers, and
 * a per-process restricted context for untrusted callers. PROJ 9.6 is the
 * minimum version because it added the file API needed to constrain file
 * access while parsing CRS definitions. A bundle is the trusted data
 * directory containing proj.db, grids, and init files. POSIX builds pin that
 * directory with a file descriptor and open bundle files relative to it;
 * Windows builds use an extended-length path and reject reparse points.
 *
 * The bundle directory is supplied at configure time with
 * --with-projdatadir. Without it, configure selects PROJ's pkg-config data
 * directory or share/proj below --with-projdir. Windows packages may locate
 * their installed bundle below PostgreSQL's share/contrib directory.
 */

#include "postgres.h"
#include "catalog/pg_authid_d.h"
#include "miscadmin.h"
#include "utils/acl.h"

#include "../postgis_config.h"
#include "pgis_proj.h"
#include "lwgeom_transform.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef WIN32
#include <io.h>
#endif

/** Gate unrestricted PROJ file access on PostgreSQL's server-file privilege. */
bool
pgis_proj_can_read_server_files(void)
{ return has_privs_of_role(GetUserId(), ROLE_PG_READ_SERVER_FILES); }

#if POSTGIS_PROJ_VERSION >= 90600 && \
    (defined(WIN32) || (defined(HAVE_OPENAT) && defined(HAVE_FSTATAT) && defined(O_NOFOLLOW) && \
			defined(O_DIRECTORY) && defined(O_CLOEXEC) && defined(AT_SYMLINK_NOFOLLOW)))
#define PGIS_PROJ_BUNDLED_FILE_API 1

#ifdef WIN32
static char proj_data[MAXPGPATH] = POSTGIS_PROJ_PKG_DATA;
#else
static const char proj_data[] = POSTGIS_PROJ_PKG_DATA;
/* Keep the trusted directory pinned so path replacement cannot redirect opens. */
static int proj_data_fd = -1;
#endif

/** Accept only a direct child of the trusted bundle directory. */
static const char *
pgis_proj_bundle_name(const char *path)
{
	const size_t root_len = strlen(proj_data);

	if (strncmp(path, proj_data, root_len) != 0 || !IS_DIR_SEP(path[root_len]))
		return NULL;

	/* The packaged resources live directly in the trusted directory. */
	const char *name = path + root_len + 1;
	if (!*name || strpbrk(name, "/\\:") || strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
		return NULL;
	return name;
}

#ifdef WIN32
/** Open a bundle file without following Windows reparse points. */
static int
pgis_proj_open_bundle(const char *name)
{
	char path[MAXPGPATH];
	wchar_t wide_path[MAXPGPATH];
	const bool unc = IS_DIR_SEP(proj_data[0]) && IS_DIR_SEP(proj_data[1]);
	const char *root = proj_data + (unc ? 2 : 0);
	const char *prefix = unc ? "\\\\?\\UNC\\" : "\\\\?\\";
	const int capacity = sizeof(path);
	int len = snprintf(path, capacity, "%s%s\\%s", prefix, root, name);

	if (len < 0 || len >= capacity)
		return -1;

	/* Extended-length paths avoid Win32 device names and path rewriting. */
	for (char *c = path; *c; c++)
		if (*c == '/')
			*c = '\\';

	if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide_path, lengthof(wide_path)))
		return -1;

	/* Open the reparse point itself so the handle check can reject it. */
	HANDLE handle = CreateFileW(wide_path,
				    GENERIC_READ,
				    FILE_SHARE_READ | FILE_SHARE_DELETE,
				    NULL,
				    OPEN_EXISTING,
				    FILE_FLAG_OPEN_REPARSE_POINT,
				    NULL);
	if (handle == INVALID_HANDLE_VALUE)
		return -1;

	BY_HANDLE_FILE_INFORMATION info;
	int fd = -1;
	if (GetFileType(handle) == FILE_TYPE_DISK && GetFileInformationByHandle(handle, &info) &&
	    !(info.dwFileAttributes &
	      (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE)))
		fd = _open_osfhandle((intptr_t)handle, _O_RDONLY | _O_BINARY | _O_NOINHERIT);
	if (fd < 0)
		CloseHandle(handle);
	return fd;
}
#else
/** Open one regular bundle file relative to the pinned directory handle. */
static int
pgis_proj_open_bundle(const char *name)
{
	/* openat prevents path traversal; these flags reject links and special files. */
	int fd = openat(proj_data_fd, name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0)
		return -1;

	struct stat info;
	/* Reject directories, devices, and FIFOs before handing the descriptor to PROJ. */
	if (fstat(fd, &info) == 0 && S_ISREG(info.st_mode))
		return fd;
	close(fd);
	return -1;
}
#endif

/** Enforce read-only access to direct children of the trusted bundle. */
static PROJ_FILE_HANDLE *
pgis_proj_open(PJ_CONTEXT *ctx, const char *path, PROJ_OPEN_ACCESS access, void *data)
{
	const char *name = pgis_proj_bundle_name(path);
	if (!name || access != PROJ_OPEN_ACCESS_READ_ONLY)
		return NULL;

	int fd = pgis_proj_open_bundle(name);
	if (fd < 0)
		return NULL;

	FILE *file = fdopen(fd, "rb");
	if (!file)
		close(fd);
	return (PROJ_FILE_HANDLE *)file;
}

/** Supply PROJ's file API with reads from the already-approved bundle handle. */
static size_t
pgis_proj_read(PJ_CONTEXT *ctx, PROJ_FILE_HANDLE *handle, void *buffer, size_t size, void *data)
{ return fread(buffer, 1, size, (FILE *)handle); }

/** Let PROJ reposition an already-approved bundle file using its file API. */
static int
pgis_proj_seek(PJ_CONTEXT *ctx, PROJ_FILE_HANDLE *handle, long long offset, int whence, void *data)
{ return fseeko((FILE *)handle, offset, whence) == 0; }

/** Let PROJ query the position of an already-approved bundle file. */
static unsigned long long
pgis_proj_tell(PJ_CONTEXT *ctx, PROJ_FILE_HANDLE *handle, void *data)
{ return ftello((FILE *)handle); }

/** Release the bundle file handle when PROJ finishes reading it. */
static void
pgis_proj_close(PJ_CONTEXT *ctx, PROJ_FILE_HANDLE *handle, void *data)
{ fclose((FILE *)handle); }

/** Let PROJ discover only regular files directly inside the trusted bundle. */
static int
pgis_proj_exists(PJ_CONTEXT *ctx, const char *path, void *data)
{
	const char *name = pgis_proj_bundle_name(path);
	if (!name)
		return false;
#ifdef WIN32
	int fd = pgis_proj_open_bundle(name);
	if (fd < 0)
		return false;
	close(fd);
	return true;
#else
	struct stat info;
	return fstatat(proj_data_fd, name, &info, AT_SYMLINK_NOFOLLOW) == 0 && S_ISREG(info.st_mode);
#endif
}

/** Deny path operations that could expose files outside the bundle. */
static int
pgis_proj_deny_path(PJ_CONTEXT *ctx, const char *path, void *data)
{ return 0; }

/** Deny renames because the restricted context must never modify files. */
static int
pgis_proj_deny_rename(PJ_CONTEXT *ctx, const char *oldpath, const char *newpath, void *data)
{ return 0; }

/** Deny writes; the restricted context reads packaged data only. */
static size_t
pgis_proj_deny_write(PJ_CONTEXT *ctx, PROJ_FILE_HANDLE *handle, const void *buffer, size_t size, void *data)
{ return 0; }

/* Route all restricted-context file operations through the checks above. */
static const PROJ_FILE_API bundled_file_api = {.version = 1,
					       .open_cbk = pgis_proj_open,
					       .read_cbk = pgis_proj_read,
					       .write_cbk = pgis_proj_deny_write,
					       .seek_cbk = pgis_proj_seek,
					       .tell_cbk = pgis_proj_tell,
					       .close_cbk = pgis_proj_close,
					       .exists_cbk = pgis_proj_exists,
					       .mkdir_cbk = pgis_proj_deny_path,
					       .unlink_cbk = pgis_proj_deny_path,
					       .rename_cbk = pgis_proj_deny_rename};

#if defined(WIN32) && !defined(POSTGIS_PROJ_PKG_DATA_EXPLICIT)
/** Locate the PROJ data shipped beside the Windows PostgreSQL installation. */
static void
pgis_proj_find_installed_bundle(void)
{
	char share[MAXPGPATH];
	char installed[MAXPGPATH];
	const int capacity = sizeof(installed);

	get_share_path(my_exec_path, share);
	int len = snprintf(
	    installed, capacity, "%s/contrib/postgis-%s.%s/proj", share, POSTGIS_MAJOR_VERSION, POSTGIS_MINOR_VERSION);
	if (len < 0 || len >= capacity || !is_absolute_path(installed))
		return;

	struct stat info;
	if (stat(installed, &info) == 0 && S_ISDIR(info.st_mode))
		strlcpy(proj_data, installed, sizeof(proj_data));
}
#endif

/** Configure a restricted context before PROJ processes untrusted SQL input. */
static PJ_CONTEXT *
pgis_proj_bundled_context(void)
{
	const char *aux_db = getenv("PROJ_AUX_DB");
	const char *paths[] = {proj_data};
	char db_path[MAXPGPATH];

	/* SQLite bypasses the file API, so PROJ_AUX_DB would evade the bundle rule. */
	if (aux_db && *aux_db)
		ereport(ERROR,
			(errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
			 errmsg("PROJ_AUX_DB cannot be used with restricted PROJ file access")));

#if defined(WIN32) && !defined(POSTGIS_PROJ_PKG_DATA_EXPLICIT)
	pgis_proj_find_installed_bundle();
#endif
	if (!is_absolute_path(proj_data))
		ereport(ERROR,
			(errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
			 errmsg("PostGIS was built with an unusable PROJ package data directory \"%s\"", proj_data),
			 errhint("Build PostGIS with --with-projdatadir pointing to the installed PROJ data.")));

	const int capacity = sizeof(db_path);
	int len = snprintf(db_path, capacity, "%s/proj.db", proj_data);
	if (len < 0 || len >= capacity)
		ereport(ERROR, (errcode(ERRCODE_PROGRAM_LIMIT_EXCEEDED), errmsg("PROJ package data path is too long")));

	/* Initialize PROJ's server settings before creating the restricted context;
	 * this preserves the configured network policy while changing file access. */
	proj_context_is_network_enabled(PJ_DEFAULT_CTX);
	PJ_CONTEXT *ctx = proj_context_create();
	if (!ctx)
		elog(ERROR, "could not create a PROJ context");

#ifndef WIN32
	proj_data_fd = open(proj_data, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (proj_data_fd < 0)
	{
		int open_errno = errno;
		proj_context_destroy(ctx);
		errno = open_errno;
		ereport(ERROR,
			(errcode_for_file_access(),
			 errmsg("could not open PROJ package data directory \"%s\": %m", proj_data)));
	}
#endif

	proj_context_set_search_paths(ctx, lengthof(paths), paths);
	bool configured = proj_context_set_fileapi(ctx, &bundled_file_api, NULL) &&
			  pgis_proj_exists(ctx, db_path, NULL) &&
			  proj_context_set_database_path(ctx, db_path, NULL, NULL);
	if (!configured)
	{
		proj_context_destroy(ctx);
#ifndef WIN32
		close(proj_data_fd);
		proj_data_fd = -1;
#endif
		ereport(ERROR,
			(errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
			 errmsg("could not configure bundled PROJ resources at \"%s\"", proj_data)));
	}

	/* PROJ's SQLite network cache bypasses the file API, so disable it here. */
	proj_grid_cache_set_enable(ctx, 0);
	return ctx;
}
#else
#define PGIS_PROJ_BUNDLED_FILE_API 0
#endif

/** Avoid promising restricted access unless this build and runtime support it. */
bool
pgis_proj_file_policy_available(void)
{
#if PGIS_PROJ_BUNDLED_FILE_API
	static int available = -1;
	if (available < 0)
	{
		PJ_INFO info = proj_info();
		available = info.major > 9 || (info.major == 9 && info.minor >= 6);
	}
	return available;
#else
	return false;
#endif
}

/** Select a context according to this role's server-file privileges. */
PJ_CONTEXT *
pgis_proj_context_for_role(bool can_read_files)
{
#if PGIS_PROJ_BUNDLED_FILE_API
	static PJ_CONTEXT *bundled;
	static int last_can_read_files = -1;

	if (pgis_proj_file_policy_available())
	{
		/* PROJ documents proj_cleanup() after PJ and PJ_CONTEXT objects have
		 * been freed. Here those objects stay alive: on PROJ 9.6 and later,
		 * init-cache entries are cloned and SQLite handles and grids are shared
		 * pointers owned per PJ. Flush on both role transitions so a definition
		 * cached for one search path cannot affect the other role. The
		 * alternative, destroying both caches and the restricted context on
		 * every transition, rebuilt each transformation on every role change. */
		if (last_can_read_files >= 0 && last_can_read_files != can_read_files)
			proj_cleanup();
		last_can_read_files = can_read_files;

		if (!can_read_files)
		{
			if (!bundled)
				bundled = pgis_proj_bundled_context();
			return bundled;
		}
	}
#endif
	return PJ_DEFAULT_CTX;
}

/** Choose a PROJ context for CRS definitions obtained from the database or SRIDs. */
PJ_CONTEXT *
pgis_proj_context(void)
{ return pgis_proj_context_for_role(pgis_proj_can_read_server_files()); }

/** Choose a PROJ context for CRS definitions and operations supplied as SQL text. */
PJ_CONTEXT *
pgis_proj_text_context(void)
{
	bool can_read_files = pgis_proj_can_read_server_files();

	if (!can_read_files && !pgis_proj_file_policy_available())
	{
		PJ_INFO info = proj_info();
		ereport(
		    ERROR,
		    (errcode(ERRCODE_INSUFFICIENT_PRIVILEGE),
		     errmsg("free-form CRS definitions need superuser or pg_read_server_files"),
		     errdetail("PROJ %d.%d cannot restrict file access in this build.", info.major, info.minor),
		     errhint("Use SRIDs or build PostGIS with PROJ 9.6 or later and support for secure file opens.")));
	}

	return pgis_proj_context_for_role(can_read_files);
}
