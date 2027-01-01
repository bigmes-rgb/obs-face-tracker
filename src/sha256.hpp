#pragma once
// SHA-256 (FIPS 180-4), to check a downloaded tracking update against the checksum GitHub publishes for it.

#include <cstddef>
#include <cstdint>
#include <string>

class sha256 {
public:
	sha256();
	void add(const void *data, size_t n);
	std::string hex(); // finishes: lowercase hex of the 32-byte digest
	// of a whole file; empty when it cannot be read
	static std::string of_file(const std::string &path);

private:
	uint32_t h[8];
	uint8_t buf[64];
	size_t used = 0;
	uint64_t total = 0;
	void block(const uint8_t *p);
};
