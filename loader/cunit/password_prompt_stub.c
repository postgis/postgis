/* Test-only libpq and terminal shims for the pgsql2shp prompt. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>

static int attempts;
static int password_matches;
static char error_msg[128];

void *
PQconnectdb(const char *conninfo)
{
	const char *expected = getenv("PGIS_TEST_EXPECTED_PASSWORD");
	size_t expected_len;
	const char *pw;

	if (!expected)
		expected = "test-password";
	expected_len = strlen(expected);

	attempts++;
	password_matches = 0;
	pw = strstr(conninfo, "password='");
	if (pw)
	{
		pw += strlen("password='");
		if (strncmp(pw, expected, expected_len) == 0 && pw[expected_len] == '\'')
			password_matches = 1;
	}
	return &attempts;
}

int
PQstatus(const void *conn)
{
	(void)conn;
	return 1;
}
int
PQconnectionNeedsPassword(const void *conn)
{
	(void)conn;
	return 1;
}
void
PQfinish(void *conn)
{ (void)conn; }
char *
PQerrorMessage(const void *conn)
{
	(void)conn;
	if (password_matches)
		snprintf(error_msg, sizeof(error_msg), "test retry reached (attempts=%d)", attempts);
	else if (attempts > 1)
		snprintf(error_msg, sizeof(error_msg), "test password mismatch (attempts=%d)", attempts);
	else
		snprintf(error_msg, sizeof(error_msg), "test initial connection failed (attempts=%d)", attempts);
	return error_msg;
}

int
tcsetattr(int fd, int action, const struct termios *settings)
{
	int (*real_tcsetattr)(int, int, const struct termios *);
	if (getenv("PGIS_TEST_FAIL_TERMIOS"))
	{
		errno = EIO;
		return -1;
	}
	real_tcsetattr = dlsym(RTLD_NEXT, "tcsetattr");
	return real_tcsetattr(fd, action, settings);
}
