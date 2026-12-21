// Stand-ins for the libobs functions the X70 glue (src/x70-v2.cpp) uses, so tests/test-x70-v2.cpp runs it without OBS.
// Log lines are kept in g_log for the test to check (and printed with X70_V2_LOG=1).
#include <obs-module.h>
#include <util/platform.h>
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <dirent.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

std::vector<std::string> g_log;

struct os_cpu_usage_info
{
	int unused;
};
struct os_dir
{
	DIR *d;
	struct os_dirent e;
};

extern "C" {
void blog(int level, const char *format, ...)
{
	(void)level;
	char b[4096];
	va_list a;
	va_start(a, format);
	vsnprintf(b, sizeof b, format, a);
	va_end(a);
	g_log.push_back(b);
	if (getenv("X70_V2_LOG"))
		printf("    log: %s\n", b);
}
uint32_t obs_get_total_frames(void)
{
	return 0;
}
uint32_t obs_get_lagged_frames(void)
{
	return 0;
}
os_cpu_usage_info_t *os_cpu_usage_info_start(void)
{
	return new os_cpu_usage_info;
}
double os_cpu_usage_info_query(os_cpu_usage_info_t *)
{
	return 0.0;
}
void os_cpu_usage_info_destroy(os_cpu_usage_info_t *i)
{
	delete i;
}
FILE *os_fopen(const char *path, const char *mode)
{
	return fopen(path, mode);
}
int os_mkdirs(const char *path)
{
	const std::string p(path);
	for (size_t i = 1; i <= p.size(); i++)
		if (i == p.size() || p[i] == '/') {
			const std::string q = p.substr(0, i);
			if (mkdir(q.c_str(), 0755) != 0 && errno != EEXIST)
				return MKDIR_ERROR;
		}
	return MKDIR_SUCCESS;
}
os_dir_t *os_opendir(const char *path)
{
	DIR *d = opendir(path);
	if (!d)
		return nullptr;
	os_dir *o = new os_dir;
	o->d = d;
	return o;
}
struct os_dirent *os_readdir(os_dir_t *o)
{
	struct dirent *e = readdir(o->d);
	if (!e)
		return nullptr;
	snprintf(o->e.d_name, sizeof o->e.d_name, "%s", e->d_name);
	o->e.directory = e->d_type == DT_DIR;
	return &o->e;
}
void os_closedir(os_dir_t *o)
{
	closedir(o->d);
	delete o;
}
int os_unlink(const char *path)
{
	return unlink(path);
}
bool os_file_exists(const char *path)
{
	return access(path, F_OK) == 0;
}
int64_t os_get_file_size(const char *path)
{
	struct stat st;
	return stat(path, &st) == 0 ? (int64_t)st.st_size : -1;
}
}
