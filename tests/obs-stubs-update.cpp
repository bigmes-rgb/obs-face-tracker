// Stand-ins for the libobs functions the tracking update uses (src/x70-update.cpp): reading GitHub's JSON answer
// (obs_data), running curl without a shell (os_process_pipe), and os_rename. For tests/test-x70-update.cpp, with
// tests/obs-stubs-v2.cpp and tests/obs-stubs-brain.cpp. The JSON reader knows only what a release listing needs:
// objects, arrays and strings (numbers, true, false and null are read and skipped).
#include <obs-module.h>
#include <util/pipe.h>
#include <util/platform.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>
#include <vector>

struct json_value
{
	enum kind { object, array, string, other } k = other;
	std::string s;
	std::vector<std::pair<std::string, json_value *>> members;
	std::vector<json_value *> items;
};
struct obs_data : json_value
{
};
struct obs_data_array : json_value
{
};

namespace {
// (the whole tree is kept until the test ends: a test process)
struct reader
{
	const char *p;
	bool ok = true;

	void space()
	{
		while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')
			p++;
	}
	std::string text()
	{
		std::string out;
		p++; // "
		while (*p && *p != '"') {
			if (*p == '\\' && p[1]) {
				p++;
				const char c = *p++;
				if (c == 'n')
					out += '\n';
				else if (c == 't')
					out += '\t';
				else if (c == 'u') {
					for (int i = 0; i < 4 && *p; i++)
						p++;
					out += '?';
				} else
					out += c;
			} else {
				out += *p++;
			}
		}
		if (*p != '"')
			ok = false;
		else
			p++;
		return out;
	}
	json_value *value()
	{
		space();
		// (made as the type the caller casts it to: an object is an obs_data, an array an obs_data_array)
		json_value *v = *p == '{'   ? new obs_data
				: *p == '[' ? (json_value *)new obs_data_array
					    : new json_value;
		if (*p == '{') {
			v->k = json_value::object;
			p++;
			space();
			while (ok && *p != '}') {
				if (*p != '"') {
					ok = false;
					break;
				}
				const std::string key = text();
				space();
				if (*p != ':') {
					ok = false;
					break;
				}
				p++;
				v->members.push_back({key, value()});
				space();
				if (*p == ',') {
					p++;
					space();
				}
			}
			if (*p == '}')
				p++;
		} else if (*p == '[') {
			v->k = json_value::array;
			p++;
			space();
			while (ok && *p && *p != ']') {
				v->items.push_back(value());
				space();
				if (*p == ',') {
					p++;
					space();
				}
			}
			if (*p == ']')
				p++;
			else
				ok = false;
		} else if (*p == '"') {
			v->k = json_value::string;
			v->s = text();
		} else if (*p) {
			while (*p && *p != ',' && *p != '}' && *p != ']')
				p++;
		} else {
			ok = false;
		}
		return v;
	}
};

json_value *member(json_value *d, const char *name)
{
	if (!d)
		return nullptr;
	for (auto &m : d->members)
		if (m.first == name)
			return m.second;
	return nullptr;
}
} // namespace

struct os_process_args
{
	std::vector<std::string> argv;
};
struct os_process_pipe
{
	FILE *f;
	pid_t pid;
};

extern "C" {
obs_data_t *obs_data_create_from_json(const char *json_string)
{
	reader r{json_string};
	r.space();
	if (*r.p != '{')
		return nullptr;
	json_value *v = r.value();
	return r.ok ? static_cast<obs_data_t *>(v) : nullptr;
}
const char *obs_data_get_string(obs_data_t *data, const char *name)
{
	json_value *v = member(data, name);
	return v && v->k == json_value::string ? v->s.c_str() : "";
}
obs_data_array_t *obs_data_get_array(obs_data_t *data, const char *name)
{
	json_value *v = member(data, name);
	return v && v->k == json_value::array ? static_cast<obs_data_array_t *>(v) : nullptr;
}
size_t obs_data_array_count(obs_data_array_t *array)
{
	return array ? array->items.size() : 0;
}
obs_data_t *obs_data_array_item(obs_data_array_t *array, size_t idx)
{
	if (!array || idx >= array->items.size() || array->items[idx]->k != json_value::object)
		return nullptr;
	return static_cast<obs_data_t *>(array->items[idx]);
}
void obs_data_release(obs_data_t *) {}
void obs_data_array_release(obs_data_array_t *) {}

struct os_process_args *os_process_args_create(const char *executable)
{
	auto *a = new os_process_args;
	a->argv.push_back(executable);
	return a;
}
void os_process_args_add_arg(struct os_process_args *args, const char *arg)
{
	args->argv.push_back(arg);
}
void os_process_args_destroy(struct os_process_args *args)
{
	delete args;
}
// As libobs does on Linux: the program found on PATH, run directly (no shell), its output read through a pipe.
os_process_pipe_t *os_process_pipe_create2(const os_process_args_t *args, const char *type)
{
	if (!args || strcmp(type, "r") != 0)
		return nullptr;
	int fd[2];
	if (pipe(fd) != 0)
		return nullptr;
	std::vector<char *> argv;
	for (const auto &s : args->argv)
		argv.push_back(const_cast<char *>(s.c_str()));
	argv.push_back(nullptr);
	const pid_t pid = fork();
	if (pid < 0) {
		close(fd[0]);
		close(fd[1]);
		return nullptr;
	}
	if (pid == 0) {
		dup2(fd[1], 1);
		close(fd[0]);
		close(fd[1]);
		execvp(argv[0], argv.data());
		_exit(127);
	}
	close(fd[1]);
	auto *p = new os_process_pipe;
	p->f = fdopen(fd[0], "r");
	p->pid = pid;
	return p;
}
size_t os_process_pipe_read(os_process_pipe_t *pp, uint8_t *data, size_t len)
{
	return pp && pp->f ? fread(data, 1, len, pp->f) : 0;
}
int os_process_pipe_destroy(os_process_pipe_t *pp)
{
	if (!pp)
		return -1;
	if (pp->f)
		fclose(pp->f);
	int st = 0;
	waitpid(pp->pid, &st, 0);
	delete pp;
	return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}
int os_rename(const char *old_path, const char *new_path)
{
	return rename(old_path, new_path);
}
}
