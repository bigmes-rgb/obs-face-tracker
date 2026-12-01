// Minimal stand-ins for the few libobs functions the camera link uses, so tests/test-x70-link.cpp can run the plugin's
// real link code (src/libvisca-thread.cpp) against tests/pretend-head.py without OBS.
#include <obs-module.h>
#include <util/platform.h>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <string>
#include <unistd.h>

extern "C" {
void blog(int level, const char *format, ...)
{
	(void)level;
	va_list a;
	va_start(a, format);
	vprintf(format, a);
	va_end(a);
	printf("\n");
}
uint64_t os_gettime_ns(void)
{
	timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}
void os_sleep_ms(uint32_t ms) { usleep(ms * 1000); }
void *bmalloc(size_t size) { return calloc(1, size); }
void bfree(void *ptr) { free(ptr); }
void *brealloc(void *ptr, size_t size) { return realloc(ptr, size); }
struct obs_data {
	long refs = 1;
	std::map<std::string, std::string> s;
	std::map<std::string, long long> i;
};
obs_data_t *obs_data_create() { return new obs_data; }
void obs_data_addref(obs_data_t *d) { d->refs++; }
void obs_data_release(obs_data_t *d)
{
	if (d && --d->refs == 0)
		delete d;
}
const char *obs_data_get_string(obs_data_t *d, const char *n) { return d->s[n].c_str(); }
long long obs_data_get_int(obs_data_t *d, const char *n) { return d->i[n]; }
void obs_data_set_string(obs_data_t *d, const char *n, const char *v) { d->s[n] = v; }
void obs_data_set_int(obs_data_t *d, const char *n, long long v) { d->i[n] = v; }
obs_property_t *obs_properties_get(obs_properties_t *, const char *) { return nullptr; }
obs_property_t *obs_properties_add_text(obs_properties_t *, const char *, const char *, enum obs_text_type) { return nullptr; }
obs_property_t *obs_properties_add_int(obs_properties_t *, const char *, const char *, int, int, int) { return nullptr; }
const char *obs_module_text(const char *t) { return t; }
}
