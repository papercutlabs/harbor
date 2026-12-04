#pragma once
// Harbor's look, read from one JSON file, harbor-appearance.json, in Harbor's configuration directory
// (PCL-1807). Every value names a choice, a step size or a theme palette entry, never a colour: the
// terminal's theme supplies every colour. A key that is absent takes the default, so an absent or
// empty file is Harbor's default look: cards one step out, no field, muted text in the theme's grey
// (Teren, Docket pk-o0Ew67Js3GxR). A value that is not allowed is refused
// with a message naming the key, what is allowed and the fix, and that key keeps its last good value.
// Watch() reports a saved change through the kernel's file events (kqueue, or inotify on Linux), so
// every running window picks it up without a timer. Schema is the file's JSON Schema; Harbor writes it
// beside the file, and the file names it in "$schema".
#include "theme.h"
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <cstdio>
#include <fcntl.h>
#include <string>
#include <unistd.h>
#include <utility>
#include <vector>
#ifdef __APPLE__
#include <sys/event.h>
#else
#include <sys/inotify.h>
#endif

namespace HarborAppearance
{
constexpr const char* FileName = "harbor-appearance.json";
constexpr const char* SchemaName = "harbor-appearance.schema.json";

struct Look
{
  int quote = 1, quoteLength = 0, messages = 0, timestamp = 1, commands = 0, buttonKey = 0, buttonEnds = 0, mentionKey = 0;
  bool paneLabel = true, outline = false;
  short titleInk = HarborTheme::Blue, outlineInk = HarborTheme::BrightBlack, focusedOutlineInk = HarborTheme::Blue;
  // Cards one step out; the input is no field (no fill of its own, no outline); muted text level 1,
  // drawn in the theme's grey, because Duet's terminfo drops the dim attribute that level 0 uses.
  HarborTheme::Steps steps{ 1, 0, 1 };
};

// Each choice key's values, in the order of the setting's integer.
struct Choice
{
  const char* key;
  int Look::*field;
  std::vector<const char*> values;
};
inline const std::vector<Choice>&
Choices()
{
  static const std::vector<Choice> choices = {
    { "quotedReplies", &Look::quote, { "plain", "left-rule", "shaded" } },
    { "quoteLength", &Look::quoteLength, { "single-line", "full-quote" } },
    { "messages", &Look::messages, { "panels", "plain" } },
    { "timestamps", &Look::timestamp, { "top-right", "bottom-right" } },
    { "commandsHint", &Look::commands, { "chat-title", "composer-divider", "above-prompt-right", "above-prompt-left",
                                         "empty-prompt", "footer-keycap", "contracts-while-typing", "prompt-key-only",
                                         "between-quota-and-chat", "off" } },
    { "buttonKey", &Look::buttonKey, { "tab", "ctrl-n", "off" } },
    { "buttonEnds", &Look::buttonEnds, { "rounded", "square" } },
    { "mentionKey", &Look::mentionKey, { "ctrl-p", "ctrl-y", "off" } },
  };
  return choices;
}
// A palette entry by its theme name: the terminal's foreground, or one of the sixteen ANSI colours.
inline const std::vector<const char*>&
InkNames()
{
  static const std::vector<const char*> names = { "black", "red", "green", "yellow", "blue", "magenta", "cyan", "white",
    "bright-black", "bright-red", "bright-green", "bright-yellow", "bright-blue", "bright-magenta", "bright-cyan",
    "bright-white" };
  return names;
}
inline std::string
InkName(short ink)
{
  if (ink < 0) return "\"foreground\"";
  if (ink < 16) return std::string("\"") + InkNames()[ink] + "\"";
  return std::to_string(ink);
}

// A small JSON reader: objects, arrays, strings, numbers, true, false and null.
struct Value
{
  enum Kind { Null, Bool, Number, String, Array, Object } kind = Null;
  bool boolean = false;
  double number = 0;
  std::string text;
  std::vector<Value> items;
  std::vector<std::pair<std::string, Value>> members;
};
struct Reader
{
  const std::string& s;
  size_t i = 0;
  std::string error;
  void Space()
  {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) ++i;
  }
  bool Fail(const std::string& what)
  {
    if (error.empty())
    {
      int line = 1;
      for (size_t k = 0; k < i && k < s.size(); ++k) line += s[k] == '\n';
      error = what + " at line " + std::to_string(line);
    }
    return false;
  }
  bool Literal(const char* word)
  {
    const std::string w(word);
    if (s.compare(i, w.size(), w) != 0) return false;
    i += w.size();
    return true;
  }
  bool Str(std::string& out)
  {
    if (i >= s.size() || s[i] != '"') return Fail("expected a string");
    for (++i; i < s.size() && s[i] != '"'; ++i)
    {
      if (s[i] != '\\') { out += s[i]; continue; }
      if (++i >= s.size()) break;
      const char c = s[i];
      if (c == 'u')
      {
        if (i + 4 >= s.size()) return Fail("bad \\u escape");
        const unsigned cp = std::stoul(s.substr(i + 1, 4), nullptr, 16);
        i += 4;
        if (cp < 0x80) out += char(cp);
        else if (cp < 0x800) { out += char(0xC0 | cp >> 6); out += char(0x80 | (cp & 63)); }
        else { out += char(0xE0 | cp >> 12); out += char(0x80 | (cp >> 6 & 63)); out += char(0x80 | (cp & 63)); }
      }
      else out += c == 'n' ? '\n' : c == 't' ? '\t' : c == 'r' ? '\r' : c == 'b' ? '\b' : c == 'f' ? '\f' : c;
    }
    if (i >= s.size()) return Fail("unterminated string");
    ++i;
    return true;
  }
  bool Parse(Value& v, int depth = 0)
  {
    Space();
    if (depth > 32) return Fail("nested too deeply");
    if (i >= s.size()) return Fail("unexpected end");
    const char c = s[i];
    if (c == '{')
    {
      v.kind = Value::Object;
      ++i, Space();
      if (i < s.size() && s[i] == '}') return ++i, true;
      for (;;)
      {
        Space();
        std::pair<std::string, Value> member;
        if (!Str(member.first)) return false;
        Space();
        if (i >= s.size() || s[i] != ':') return Fail("expected ':'");
        ++i;
        if (!Parse(member.second, depth + 1)) return false;
        v.members.push_back(std::move(member));
        Space();
        if (i < s.size() && s[i] == ',') { ++i; continue; }
        if (i < s.size() && s[i] == '}') return ++i, true;
        return Fail("expected ',' or '}'");
      }
    }
    if (c == '[')
    {
      v.kind = Value::Array;
      ++i, Space();
      if (i < s.size() && s[i] == ']') return ++i, true;
      for (;;)
      {
        v.items.emplace_back();
        if (!Parse(v.items.back(), depth + 1)) return false;
        Space();
        if (i < s.size() && s[i] == ',') { ++i; continue; }
        if (i < s.size() && s[i] == ']') return ++i, true;
        return Fail("expected ',' or ']'");
      }
    }
    if (c == '"') return v.kind = Value::String, Str(v.text);
    if (Literal("true")) return v.kind = Value::Bool, v.boolean = true, true;
    if (Literal("false")) return v.kind = Value::Bool, true;
    if (Literal("null")) return true;
    const size_t start = i;
    while (i < s.size() && (isdigit((unsigned char)s[i]) || strchr("+-.eE", s[i]))) ++i;
    if (i == start) return Fail("unexpected character");
    v.kind = Value::Number;
    v.number = atof(s.substr(start, i - start).c_str());
    return true;
  }
};

inline std::string
Quoted(const Value& v)
{
  switch (v.kind)
  {
    case Value::String: return "\"" + v.text + "\"";
    case Value::Number: { char b[32]; snprintf(b, sizeof b, "%g", v.number); return b; }
    case Value::Bool: return v.boolean ? "true" : "false";
    case Value::Null: return "null";
    default: return v.kind == Value::Array ? "a list" : "an object";
  }
}

// The file's text applied over the defaults. A refused value keeps its value in last; each refusal
// is one message in errors. Text that is not JSON keeps all of last.
inline Look
Parse(const std::string& text, const Look& last, std::vector<std::string>& errors)
{
  Value root;
  Reader reader{ text, 0, {} };
  bool parsed = text.find_first_not_of(" \t\r\n") == std::string::npos ? (root.kind = Value::Object, true) : reader.Parse(root);
  if (parsed) { reader.Space(); if (reader.i < text.size()) parsed = reader.Fail("text after the end"); }
  if (!parsed || root.kind != Value::Object)
  {
    errors.push_back(std::string(FileName) + " is not a JSON object (" + (parsed ? "the top level must be { }" : reader.error) +
                     "); fix the syntax. Kept the last good look.");
    return last;
  }
  Look look;
  auto refuse = [&](const std::string& key, const Value& v, const std::string& allowed, const std::string& kept) {
    errors.push_back(key + ": " + Quoted(v) + " refused; use " + allowed + ". Kept " + kept + ".");
  };
  auto step = [&](const std::string& key, const Value& v, int max, int& field, int lastValue) {
    if (v.kind == Value::Number && v.number == std::floor(v.number) && v.number >= 0 && v.number <= max)
      field = int(v.number);
    else
    {
      field = lastValue;
      refuse(key, v, "a whole number from 0 to " + std::to_string(max), std::to_string(lastValue));
    }
  };
  auto boolean = [&](const std::string& key, const Value& v, bool& field, bool lastValue) {
    if (v.kind == Value::Bool) field = v.boolean;
    else { field = lastValue; refuse(key, v, "true or false", lastValue ? "true" : "false"); }
  };
  auto ink = [&](const std::string& key, const Value& v, short& field, short lastValue) {
    if (v.kind == Value::Number && v.number == std::floor(v.number) && v.number >= 0 && v.number <= 255)
      return void(field = short(v.number));
    if (v.kind == Value::String && v.text == "foreground") return void(field = HarborTheme::Default);
    for (size_t k = 0; v.kind == Value::String && k < InkNames().size(); ++k)
      if (v.text == InkNames()[k]) return void(field = short(k));
    field = lastValue;
    refuse(key, v,
           "a theme palette name (\"blue\", \"bright-black\", \"foreground\"…) or index 0-255, not hex",
           InkName(lastValue));
  };
  auto object = [&](const std::string& key, const Value& v, const std::vector<std::string>& keys) {
    if (v.kind == Value::Object) return true;
    std::string list;
    for (const auto& k : keys) list += (list.empty() ? "" : ", ") + k;
    errors.push_back(key + ": " + Quoted(v) + " refused; use an object with " + list + ". Kept the last good values.");
    return false;
  };
  auto unknown = [&](const std::string& key, const std::vector<std::string>& keys) {
    std::string list;
    for (const auto& k : keys) list += (list.empty() ? "" : ", ") + k;
    errors.push_back(key + " is not a setting; remove it or use one of " + list + ".");
  };
  std::vector<std::string> top = { "$schema", "title", "cards", "input", "mutedText" };
  for (const auto& c : Choices()) top.push_back(c.key);
  for (const auto& [key, v] : root.members)
  {
    bool known = key == "$schema";
    for (const auto& c : Choices())
    {
      if (key != c.key) continue;
      known = true;
      std::string list;
      for (auto name : c.values) list += std::string(list.empty() ? "" : ", ") + "\"" + name + "\"";
      look.*c.field = last.*c.field;
      bool found = false;
      for (size_t k = 0; v.kind == Value::String && k < c.values.size(); ++k)
        if (v.text == c.values[k]) look.*c.field = int(k), found = true;
      if (!found) refuse(key, v, "one of " + list, std::string("\"") + c.values[last.*c.field] + "\"");
    }
    if (key == "title")
    {
      known = true;
      look.paneLabel = last.paneLabel, look.titleInk = last.titleInk;
      if (object(key, v, { "paneLabel", "focusedInk" }))
      {
        look.paneLabel = Look().paneLabel, look.titleInk = Look().titleInk;
        for (const auto& [k, w] : v.members)
          if (k == "paneLabel") boolean("title.paneLabel", w, look.paneLabel, last.paneLabel);
          else if (k == "focusedInk") ink("title.focusedInk", w, look.titleInk, last.titleInk);
          else unknown("title." + k, { "paneLabel", "focusedInk" });
      }
    }
    if (key == "cards")
    {
      known = true;
      look.steps.cards = last.steps.cards;
      if (object(key, v, { "step" }))
      {
        look.steps.cards = Look().steps.cards;
        for (const auto& [k, w] : v.members)
          if (k == "step") step("cards.step", w, 4, look.steps.cards, last.steps.cards);
          else unknown("cards." + k, { "step" });
      }
    }
    if (key == "input")
    {
      known = true;
      const std::vector<std::string> keys = { "fillStep", "outline", "outlineInk", "focusedOutlineInk" };
      look.steps.field = last.steps.field, look.outline = last.outline;
      look.outlineInk = last.outlineInk, look.focusedOutlineInk = last.focusedOutlineInk;
      if (object(key, v, keys))
      {
        const Look d;
        look.steps.field = d.steps.field, look.outline = d.outline, look.outlineInk = d.outlineInk, look.focusedOutlineInk = d.focusedOutlineInk;
        for (const auto& [k, w] : v.members)
          if (k == "fillStep") step("input.fillStep", w, 4, look.steps.field, last.steps.field);
          else if (k == "outline") boolean("input.outline", w, look.outline, last.outline);
          else if (k == "outlineInk") ink("input.outlineInk", w, look.outlineInk, last.outlineInk);
          else if (k == "focusedOutlineInk") ink("input.focusedOutlineInk", w, look.focusedOutlineInk, last.focusedOutlineInk);
          else unknown("input." + k, keys);
      }
    }
    if (key == "mutedText")
    {
      known = true;
      look.steps.muted = last.steps.muted;
      if (object(key, v, { "level" }))
      {
        look.steps.muted = Look().steps.muted;
        for (const auto& [k, w] : v.members)
          if (k == "level") step("mutedText.level", w, 3, look.steps.muted, last.steps.muted);
          else unknown("mutedText." + k, { "level" });
      }
    }
    if (!known) unknown(key, top);
  }
  return look;
}

// The file Harbor writes when a setting is chosen in its own menu: every key, with "$schema".
inline std::string
Write(const Look& look)
{
  std::string out = "{\n  \"$schema\": \"" + std::string(SchemaName) + "\",\n";
  for (const auto& c : Choices())
    out += "  \"" + std::string(c.key) + "\": \"" + c.values[look.*c.field] + "\",\n";
  out += "  \"title\": { \"paneLabel\": " + std::string(look.paneLabel ? "true" : "false") +
         ", \"focusedInk\": " + InkName(look.titleInk) + " },\n";
  out += "  \"cards\": { \"step\": " + std::to_string(look.steps.cards) + " },\n";
  out += "  \"input\": { \"fillStep\": " + std::to_string(look.steps.field) + ", \"outline\": " +
         (look.outline ? "true" : "false") + ", \"outlineInk\": " + InkName(look.outlineInk) +
         ", \"focusedOutlineInk\": " + InkName(look.focusedOutlineInk) + " },\n";
  out += "  \"mutedText\": { \"level\": " + std::to_string(look.steps.muted) + " }\n}\n";
  return out;
}

// Reports a change to the file, whether it is written in place or replaced by a rename, from the
// kernel's events on the file and its directory. Changed() never waits.
class Watch
{
public:
  ~Watch() { Stop(); }
  void Start(const std::string& directory)
  {
    Stop();
    m_Directory = directory;
#ifdef __APPLE__
    m_Queue = kqueue();
    if (m_Queue < 0) return;
    m_Dir = open(directory.c_str(), O_EVTONLY);
    if (m_Dir >= 0)
    {
      struct kevent change;
      EV_SET(&change, m_Dir, EVFILT_VNODE, EV_ADD | EV_CLEAR, NOTE_WRITE, 0, nullptr);
      kevent(m_Queue, &change, 1, nullptr, 0, nullptr);
    }
    ArmFile();
#else
    m_Queue = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (m_Queue >= 0)
      inotify_add_watch(m_Queue, directory.c_str(), IN_CLOSE_WRITE | IN_MOVED_TO | IN_CREATE | IN_DELETE | IN_MODIFY);
#endif
  }
  bool Changed()
  {
    if (m_Queue < 0) return false;
    bool changed = false;
#ifdef __APPLE__
    struct kevent events[8];
    const struct timespec none = { 0, 0 };
    int n;
    while ((n = kevent(m_Queue, nullptr, 0, events, 8, &none)) > 0)
      changed = true;
    if (changed) ArmFile(); // a replaced file is a new file to watch
#else
    // Only events naming the appearance file count; other files in the directory change while composing.
    alignas(struct inotify_event) char buffer[4096];
    ssize_t n;
    while ((n = read(m_Queue, buffer, sizeof buffer)) > 0)
      for (char* at = buffer; at < buffer + n;)
      {
        const auto* event = reinterpret_cast<const struct inotify_event*>(at);
        if (event->len > 0 && std::string(event->name) == FileName) changed = true;
        at += sizeof(struct inotify_event) + event->len;
      }
#endif
    return changed;
  }
  void Stop()
  {
    if (m_File >= 0) close(m_File);
    if (m_Dir >= 0) close(m_Dir);
    if (m_Queue >= 0) close(m_Queue);
    m_File = m_Dir = m_Queue = -1;
  }

private:
#ifdef __APPLE__
  void ArmFile()
  {
    if (m_File >= 0) close(m_File);
    m_File = open((m_Directory + "/" + FileName).c_str(), O_EVTONLY);
    if (m_File < 0) return;
    struct kevent change;
    EV_SET(&change, m_File, EVFILT_VNODE, EV_ADD | EV_CLEAR, NOTE_WRITE | NOTE_EXTEND | NOTE_DELETE | NOTE_RENAME, 0, nullptr);
    kevent(m_Queue, &change, 1, nullptr, 0, nullptr);
  }
#endif
  std::string m_Directory;
  int m_Queue = -1, m_Dir = -1, m_File = -1;
};

// The JSON Schema Harbor writes beside the file. Every key has a one-line description and its allowed values.
constexpr const char* Schema = R"SCHEMA({
  "$schema": "https://json-schema.org/draft/2020-12/schema",
  "$id": "harbor-appearance.schema.json",
  "title": "Harbor appearance",
  "description": "Harbor's look. Every colour comes from the terminal's Ghostty theme: values name choices, step sizes or theme palette entries, never hex colours. A missing key takes its default; a missing file is Harbor's default look. Harbor applies a saved change in every open window at once, and refuses a value that is not allowed with a message in the status line, keeping that key's last good value.",
  "type": "object",
  "additionalProperties": false,
  "$defs": {
    "ink": {
      "description": "A colour from the terminal theme: its text colour (\"foreground\"), one of its sixteen ANSI colours by name, or a theme palette index 0-255 (232-255 is the grey ramp Ghostty builds from the theme with palette-generate).",
      "oneOf": [
        { "enum": ["foreground", "black", "red", "green", "yellow", "blue", "magenta", "cyan", "white", "bright-black", "bright-red", "bright-green", "bright-yellow", "bright-blue", "bright-magenta", "bright-cyan", "bright-white"] },
        { "type": "integer", "minimum": 0, "maximum": 255 }
      ]
    }
  },
  "properties": {
    "$schema": { "description": "Path or URL of this schema, for editors and agents.", "type": "string" },
    "quotedReplies": { "description": "How a reply shows the message it quotes: no mark, a rule down its left side, or a shaded band.", "enum": ["plain", "left-rule", "shaded"], "default": "left-rule" },
    "quoteLength": { "description": "How much of a quoted message a reply shows: its first line, or all of it.", "enum": ["single-line", "full-quote"], "default": "single-line" },
    "messages": { "description": "Whether each message sits in a filled card (panels) or straight on the background (plain).", "enum": ["panels", "plain"], "default": "panels" },
    "timestamps": { "description": "Where a message's time sits in its card.", "enum": ["top-right", "bottom-right"], "default": "bottom-right" },
    "commandsHint": { "description": "Where the Ctrl+/ Commands hint is shown.", "enum": ["chat-title", "composer-divider", "above-prompt-right", "above-prompt-left", "empty-prompt", "footer-keycap", "contracts-while-typing", "prompt-key-only", "between-quota-and-chat", "off"], "default": "chat-title" },
    "buttonKey": { "description": "The key that moves the keyboard onto a message's Telegram buttons.", "enum": ["tab", "ctrl-n", "off"], "default": "tab" },
    "buttonEnds": { "description": "Whether a Telegram button's ends are rounded or square.", "enum": ["rounded", "square"], "default": "rounded" },
    "mentionKey": { "description": "The key that lists a group's members to mention, besides typing @.", "enum": ["ctrl-p", "ctrl-y", "off"], "default": "ctrl-p" },
    "title": {
      "description": "The pane's title line.",
      "type": "object",
      "additionalProperties": false,
      "properties": {
        "paneLabel": { "description": "Show Duet's pane label (D, 1 or 2) before the chat name.", "type": "boolean", "default": true },
        "focusedInk": { "description": "Theme colour of the title while the pane has the keyboard.", "$ref": "#/$defs/ink", "default": "blue" }
      }
    },
    "cards": {
      "description": "Message cards.",
      "type": "object",
      "additionalProperties": false,
      "properties": {
        "step": { "description": "How many theme grey-ramp steps further from the background every card is drawn (0 is the quietest visible step).", "type": "integer", "minimum": 0, "maximum": 4, "default": 1 }
      }
    },
    "input": {
      "description": "The input field (the › row at the bottom of each pane).",
      "type": "object",
      "additionalProperties": false,
      "properties": {
        "fillStep": { "description": "How many theme grey-ramp steps further from the background than the cards the field's fill is (0 is the cards' fill).", "type": "integer", "minimum": 0, "maximum": 4, "default": 0 },
        "outline": { "description": "Draw a thin outline on the field's edge.", "type": "boolean", "default": false },
        "outlineInk": { "description": "Theme colour of the outline while the pane does not have the keyboard.", "$ref": "#/$defs/ink", "default": "bright-black" },
        "focusedOutlineInk": { "description": "Theme colour of the outline while the pane has the keyboard.", "$ref": "#/$defs/ink", "default": "blue" }
      }
    },
    "mutedText": {
      "description": "Secondary text: times, hints, the unfocused title.",
      "type": "object",
      "additionalProperties": false,
      "properties": {
        "level": { "description": "0 uses the terminal's dim attribute; 1-3 draw it in the theme grey-ramp step 5/8, 6/8 or 7/8 of the way from the background to the text colour (needs Ghostty palette-generate; otherwise as 0).", "type": "integer", "minimum": 0, "maximum": 3, "default": 1 }
      }
    }
  }
}
)SCHEMA";
} // namespace HarborAppearance
