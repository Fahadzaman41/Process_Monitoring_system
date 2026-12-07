#pragma once
// =============================================================================
//  Utils.h - small string / file / time helpers shared by every module
// =============================================================================
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace util {

// Reads an entire (small) file into memory. Returns false if unreadable.
bool readFile(const std::string& path, std::string& out);

// Reads the first line of a file (without the trailing newline).
bool readFirstLine(const std::string& path, std::string& out);

// String helpers -----------------------------------------------------------------
std::string trim(const std::string& s);
std::string toLower(std::string s);
std::vector<std::string> split(const std::string& s, char delim);
std::vector<std::string> splitWhitespace(const std::string& s);
bool startsWith(const std::string& s, const std::string& prefix);
bool endsWith(const std::string& s, const std::string& suffix);
bool contains(const std::string& s, const std::string& needle);

// URL / query helpers --------------------------------------------------------------
std::string urlDecode(const std::string& s);
std::map<std::string, std::string> parseQuery(const std::string& query);

// Time helpers ----------------------------------------------------------------------
// Formats an epoch timestamp with an strftime format string (local time).
std::string formatTime(long long epochSeconds, const std::string& fmt);
// "YYYY-MM-DD HH:MM:SS"
std::string formatEpoch(long long epochSeconds);
long long nowMillis();          // milliseconds since unix epoch
long long monotonicSeconds();   // CLOCK_MONOTONIC in seconds (double precision kept)
std::string formatDuration(long long seconds);  // "2d 3h 12m 45s"

// Formatting --------------------------------------------------------------------------
std::string formatBytes(double bytes);  // 1048576 -> "1.00 MB"

// Numbers -------------------------------------------------------------------------------
bool parseIntSafe(const std::string& s, long long& out);
bool parseDoubleSafe(const std::string& s, double& out);

// Filesystem ------------------------------------------------------------------------------
std::string directoryOf(const std::string& path);  // dirname()
bool mkdirRecursive(const std::string& path);
bool fileExists(const std::string& path);
std::string exeDirectory();  // directory of the running executable (/proc/self/exe)

}  // namespace util
