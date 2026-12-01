// The SHA-256 that checks a downloaded tracking update (src/sha256.cpp), against Python's: test-sha256 <file>...
#include "../src/sha256.hpp"
#include <cstdio>

int main(int argc, char **argv)
{
	for (int i = 1; i < argc; i++)
		printf("%s\n", sha256::of_file(argv[i]).c_str());
	return 0;
}
