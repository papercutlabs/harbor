#pragma once
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

// One picker invocation. The app owns its private directory; the CLI owns completion.
struct HarborPickerOptions
{
  bool enabled = false;
  std::string result, context;
  std::set<int> slots;
  int previewLines = 1;
  bool Hosted() const { return !result.empty(); }
  static std::set<int> Slots(const std::string& text)
  {
    std::set<int> values;
    if (text.empty()) return values;
    for (size_t i = 0; i < text.size(); ++i)
    {
      if ((i % 2 == 0 && (text[i] < '1' || text[i] > '9')) || (i % 2 && text[i] != ','))
        throw std::invalid_argument("Picker slots must be comma-separated digits from 1 to 9.");
      if (i % 2 == 0) values.insert(text[i] - '0');
    }
    if (text.back() == ',') throw std::invalid_argument("Picker slots need a digit after each comma.");
    return values;
  }
  void Validate() const
  {
    if (!enabled && (Hosted() || !context.empty() || !slots.empty() || previewLines != 1))
      throw std::invalid_argument("Picker options require --picker.");
    if (!Hosted() && (!context.empty() || !slots.empty()))
      throw std::invalid_argument("Picker placement actions require --picker-result naming a fresh output file.");
    if (previewLines != 1 && previewLines != 2)
      throw std::invalid_argument("--picker-preview-lines must be 1 or 2.");
    for (const auto& path : {result, context})
      if (!path.empty() && path.front() != '/') throw std::invalid_argument("Picker paths must be absolute.");
    struct stat info;
    if (Hosted() && (lstat(result.c_str(), &info) == 0 || errno != ENOENT))
      throw std::invalid_argument("Picker result already exists or cannot be inspected. Choose a fresh output file; existing data is not replaced.");
  }
  std::set<int> AvailableSlots(bool& ready) const
  {
    ready = context.empty();
    if (context.empty()) return slots;
    std::ifstream input(context);
    std::string header, status, value;
    if (!std::getline(input, header) || header != "pcl.duet.picker.context.v1" ||
        !std::getline(input, status) || status != "ready\t1" || !std::getline(input, value) ||
        value.rfind("slots\t", 0) != 0) return {};
    try { auto parsed = Slots(value.substr(6)); ready = true; return parsed; }
    catch (...) { return {}; }
  }
  bool Publish(const std::string& value, std::string& error) const
  {
    if (!Hosted()) return true;
    const auto temporary = result + "." + std::to_string(getpid()) + ".new";
    const int fd = open(temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) { error = strerror(errno); return false; }
    size_t offset = 0;
    bool ok = true;
    while (offset < value.size())
    {
      const auto count = write(fd, value.data() + offset, value.size() - offset);
      if (count < 0 && errno == EINTR) continue;
      if (count <= 0) { ok = false; break; }
      offset += size_t(count);
    }
    if (ok && fsync(fd) != 0) ok = false;
    const int saved = errno;
    close(fd);
    // link publishes atomically without overwriting a caller's existing file.
    if (ok && link(temporary.c_str(), result.c_str()) != 0) { ok = false; error = strerror(errno); }
    if (!ok && error.empty()) error = strerror(saved);
    unlink(temporary.c_str());
    return ok;
  }
};
