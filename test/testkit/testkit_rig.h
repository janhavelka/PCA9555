// For the test of a console on a PC: a person or a program that types, and the documents of the console. Never for a board.
// Needs no test frame: a check returns what is wrong, and "" if nothing is. README.md of the console says how to use it.
#pragma once

#if defined(ARDUINO) || defined(ESP_PLATFORM)
#error "testkit_rig.h is only for tests on a PC"
#endif

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <sstream>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "testkit_console.h"

namespace testkit {

using Lines = std::vector<std::string>;
using Table = std::vector<Row>;

// ---------------------------------------------------------------- texts and files
inline bool has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }
inline bool starts(const std::string& text, const std::string& part) { return text.compare(0, part.size(), part) == 0; }
inline size_t count(const std::string& text, const std::string& part) {
  size_t n = 0;
  for (size_t at = 0; (at = text.find(part, at)) != std::string::npos; at += part.size()) ++n;
  return n;
}
inline Lines linesOf(const std::string& text) {
  Lines lines;
  std::istringstream in(text);
  for (std::string line; std::getline(in, line);) lines.push_back(line);
  return lines;
}
/// What people see: without colours, and "\n" as line end.
inline std::string shown(const std::string& text) {
  std::string out;
  for (size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '\x1b') i = std::min(text.find('m', i), text.size() - 1);
    else if (text[i] != '\r') out += text[i];
  }
  return out;
}
/// Folder of a file with a slash at the end: folderOf(__FILE__) + "../" is the library.
inline std::string folderOf(const std::string& file) { return file.substr(0, file.find_last_of("/\\") + 1); }
inline bool load(const std::string& name, std::string& text) {
  std::ifstream file(name, std::ios::binary);
  text = shown({std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()});
  return file.good();
}
/// Writes the new text, or says where the stored one is different.
inline std::string store(const std::string& name, const std::string& stored, const std::string& now, bool write) {
  if (stored == now) return "";
  if (write) return std::ofstream(name, std::ios::binary) << now ? "" : "cannot write " + name;
  const Lines old = linesOf(stored), fresh = linesOf(now);
  std::string command;
  for (size_t i = 0; i < std::max(old.size(), fresh.size()); ++i) {
    const std::string wanted = i < old.size() ? old[i] : "(end)", seen = i < fresh.size() ? fresh[i] : "(end)";
    if (starts(seen, "> ") && seen.size() > 2) command = " after " + seen;
    if (starts(seen, "```")) command = "";
    if (wanted != seen) return name + " line " + std::to_string(i + 1) + command + "\n  wanted: " + wanted + "\n  seen:   " + seen + "\nIf this is right, write it with --write.";
  }
  return "";
}

// ---------------------------------------------------------------- rows
/// Does the row take this line? With "confirm", if it needs that.
inline bool fits(const Row& row, std::string_view line) {
  std::string_view second = row.name, rest = line;
  const std::string_view first = detail::cut(second, ' '), word = detail::word(rest);
  const bool isAlias = detail::place(row.aliases, ',', word) >= 0;
  if (!isAlias && (word != first || (!second.empty() && detail::word(rest) != second))) return false;
  if (!detail::takeConfirm(rest) && needsConfirm(row.cls)) return false;
  return row.builtin == Row::Builtin::Help || detail::firstWrong(row, rest) == 0;
}
/// The row that runs for this line (K01), or nullptr.
inline const Row* rowOf(const Table& table, std::string_view line) {
  const auto strength = [](const Row& row) { return std::make_tuple(has(row.name, " "), row.isOff, row.cls); };
  const Row* best = nullptr;
  for (const Row& row : table) {
    if (fits(row, line) && (!best || strength(row) > strength(*best))) best = &row;
  }
  return best;
}
/// A line that works, if the row has an example or needs none.
inline std::string lineOf(const Row& row) {
  if (row.sample[0]) return row.sample;
  if (row.builtin == Row::Builtin::Help) return "help";
  if (row.builtin == Row::Builtin::Color) return "color off";
  return std::string(row.name) + (row.args[0] ? " " : "") + row.args + (needsConfirm(row.cls) ? " confirm" : "");
}

// ---------------------------------------------------------------- talking
/// The line as a program sends it.
inline std::string request(unsigned number, const std::string& line, const std::string& boot = "5c1f09ae") {
  const std::string body = "@" + std::to_string(number) + " " + boot + " " + line;
  char tail[12];
  std::snprintf(tail, sizeof tail, " *%08x\n", static_cast<unsigned>(crc32(0, body)));
  return body + tail;
}

/// The port of the console with somebody in front of it. Time passes only in the model of the chip.
class Rig final : public Port {
 public:
  /// now: ms of the model. sleep: 1 ms passes there. poll: one turn of the main program.
  Rig(std::function<uint32_t()> now, std::function<void()> sleep, std::function<void()> poll) : now_(std::move(now)), sleep_(std::move(sleep)), poll_(std::move(poll)) {
    framework = "pc";
    frameworkVersion = "1";
    target = "host";
    for (size_t i = 0; i < 6; ++i) board[i] = "a1b2c3"[i];
  }
  /// Types the line and gives the answer up to the next prompt, "" only waits for it. The other lines follow during the job,
  /// each one when the console has been quiet for 40 ms. They stand behind ">> " in the answer.
  std::string say(const std::string& line, const Lines& during = {}) {
    if (!line.empty()) type(line + "\n");
    return run(during, false, [this] { return out_.size() > 1 && out_.compare(out_.size() - 2, 2, "> ") == 0; });
  }
  /// The same from a program, up to the record with the end.
  std::string ask(const std::string& line, const Lines& during = {}) {
    type(request(++requests_, line));
    const std::string end = " req=" + std::to_string(requests_) + " type=done ";
    return run(during, true, [this, end] { return has(out_, end) && out_.back() == '\n'; });
  }
  /// Nobody types, the main program goes on.
  void wait(uint32_t ms) {
    for (const uint32_t start = now(); now() - start < ms;) poll_();
  }
  /// For a moment that the test chooses, such as before the third transfer: type("cancel\n").
  void type(const std::string& text) { typed_ += text; }

  std::function<void()> onQuiet;  // each time the console looks for input and there is none
  uint32_t longestGapMs = 0;      // in which it did not look for input

  int read() override {
    const uint32_t time = now();
    if (readAt_) longestGapMs = std::max(longestGapMs, time - readAt_);
    readAt_ = time;
    if (typed_.empty() && onQuiet) onQuiet();
    if (typed_.empty()) return NONE;
    const char c = typed_[0];
    typed_.erase(0, 1);
    return static_cast<unsigned char>(c);
  }
  size_t write(const char* data, size_t size) override { return out_.append(data, size), size; }
  uint32_t now() override { return now_(); }
  void sleep() override { sleep_(); }
  uint32_t random() override { return 0x5c1f09ae; }

 private:
  std::string run(Lines during, bool isProgram, const std::function<bool()>& hasEnded) {
    size_t seen = 0;
    uint32_t since = now();
    const auto quietMs = [&] {
      if (out_.size() != seen) seen = out_.size(), since = now();
      return now() - since;
    };
    const bool isMine = !during.empty();
    const auto typeNext = [&] {
      if (during.empty() || quietMs() < 40) return;
      out_ += ">> " + during.front() + "\n";
      type(isProgram ? request(++requests_, during.front()) : during.front() + "\n");
      during.erase(during.begin());
    };
    if (isMine) onQuiet = typeNext;
    for (bool isStill = false; !isStill || !hasEnded();) {
      const size_t before = out_.size();
      poll_();
      isStill = typed_.empty() && out_.size() == before;
      if (quietMs() < 3600000) continue;
      out_ += "(no end after one hour)\n";
      break;
    }
    if (isMine) onQuiet = nullptr;
    std::string text;
    std::swap(text, out_);
    return shown(text);
  }

  std::function<uint32_t()> now_;
  std::function<void()> sleep_, poll_;
  std::string typed_, out_;
  uint32_t readAt_ = 0;
  unsigned requests_ = 0;
};

// ---------------------------------------------------------------- documents
/// The commands of a stored session: a "> " line, and behind it the ">> " lines that were typed during its job.
inline std::vector<Lines> commandsOf(const std::string& stored) {
  std::vector<Lines> commands;
  for (const std::string& line : linesOf(stored)) {
    const bool isDuring = starts(line, ">> ") || starts(line, "> >> ");
    if (isDuring && !commands.empty()) commands.back().push_back(line.substr(line.find(">> ") + 3));
    if (!isDuring && starts(line, "> ") && line.size() > 2) commands.push_back({line.substr(2)});
  }
  return commands;
}
/// Types the stored session again. The console must say the same as before, and every row of the table must run.
/// start: what the console said before the first command.
inline std::string session(Rig& rig, const std::string& start, const Table& table, const std::string& file, bool write) {
  std::string stored, now = start, missing;
  if (!load(file, stored)) return "cannot read " + file;
  std::vector<const Row*> seen;
  for (const Lines& lines : commandsOf(stored)) {
    for (const std::string& line : lines) seen.push_back(rowOf(table, line));
    now += lines[0] + "\n" + rig.say(lines[0], {lines.begin() + 1, lines.end()});
    rig.wait(20);  // nobody types faster
  }
  for (const Row& row : table) {
    if (std::find(seen.begin(), seen.end(), &row) == seen.end()) missing += "\n> " + lineOf(row);
  }
  if (!missing.empty()) return file + " has no line for these rows. Add one for each and run with --write:" + missing;
  return store(file, stored, now + "\n", write);
}
/// The list of help stands in the README behind this mark.
inline std::string commandList(Rig& rig, const std::string& file, bool write) {
  const std::string mark = "<!-- commands -->\n```text\n";
  std::string stored;
  if (!load(file, stored)) return "cannot read " + file;
  const size_t from = stored.find(mark) + mark.size(), to = stored.find("```", from);
  if (!has(stored, mark) || to == std::string::npos) return file + " needs these lines for the list of commands:\n" + mark + "```";
  const std::string help = rig.say("help");
  const size_t list = help.find('\n') + 1;  // behind the title
  return store(file, stored, stored.substr(0, from) + help.substr(list, help.find("[I] help: ") - list) + stored.substr(to), write);
}
/// README.md and all .md files below docs/ and examples/.
inline Lines documentsOf(const std::string& root) {
  Lines files = {root + "README.md"};
  for (const char* const folder : {"docs", "examples"}) {
    std::error_code none;  // no such folder
    for (const auto& file : std::filesystem::recursive_directory_iterator(root + folder, none)) {
      if (file.path().extension() == ".md") files.push_back(file.path().generic_string());
    }
  }
  return files;
}
/// The console takes every "> " line in a code block of the documents. The line runs, and a job is stopped.
inline std::string documented(Rig& rig, const std::string& root) {
  size_t found = 0;
  std::string wrong;
  for (const std::string& file : documentsOf(root)) {
    std::string text;
    if (!load(file, text)) return "cannot read " + file;
    bool isBlock = false;
    size_t number = 0;
    for (const std::string& line : linesOf(text)) {
      ++number;
      if (starts(line, "```")) isBlock = !isBlock;
      if (!isBlock || !starts(line, "> ")) continue;
      ++found;
      const std::string answer = rig.ask(line.substr(2), {"cancel"});
      for (const std::string code : {"UNKNOWN_COMMAND", "BAD_ARGUMENT", "CONFIRM_MISSING"}) {
        if (has(answer, " code=" + code + " ")) wrong += (wrong.empty() ? "" : "\n") + file + " line " + std::to_string(number) + ": " + line + "\n  wanted: a line that the console takes\n  seen:   " + code;
      }
    }
  }
  return found ? wrong : "the documents have no command, a \"> \" line in a code block";
}

}  // namespace testkit
