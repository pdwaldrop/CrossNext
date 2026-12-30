#include "OnlineLookup.h"

#include <ArduinoJson.h>

#include <cctype>
#include <cstdio>
#include <cstring>
#include <string_view>

namespace onlinelookup {
namespace {

std::string encode(const std::string& text) {
  std::string out;
  for (const char value : text) {
    const auto c = static_cast<unsigned char>(value);
    if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || std::strchr("-_.~", c)) {
      out += value;
    } else {
      char escaped[4];
      std::snprintf(escaped, sizeof(escaped), "%%%02X", c);
      out += escaped;
    }
  }
  return out;
}

Status failure(const int code) {
  if (code < 0) return static_cast<Status>(-code);
  if (code == 429 || code == 503) return Status::Busy;
  return Status::Failed;
}

bool read(const std::string& body, const char* filter, JsonDocument& result) {
  JsonDocument wanted;
  deserializeJson(wanted, filter, std::strlen(filter));
  return !deserializeJson(result, body.data(), body.size(), DeserializationOption::Filter(wanted));
}

void trimEnd(std::string& text) {
  while (!text.empty() && static_cast<unsigned char>(text.back()) <= ' ') text.pop_back();
}

std::string plainTitle(const std::string_view title) {
  std::string plain;
  for (const char value : title.substr(0, title.find_first_of(":;("))) {
    const auto c = static_cast<unsigned char>(value);
    if (c >= 0x80 || std::isalnum(c)) plain += static_cast<char>(std::tolower(c));
  }
  return plain;
}

// Characters often redirect to the book's own article, which says nothing about them.
Status accepted(const std::string& query, const char* book, const Answer& answer) {
  const auto title = plainTitle(answer.title);
  return !title.empty() && title == plainTitle(book) && title != plainTitle(query) ? Status::OnlyBook : Status::Ok;
}

}  // namespace

Status wikipedia(const Transport& send, const std::string& query, const char* book, const char* languageTag,
                 Answer& answer) {
  const std::string site = "https://" + std::string(languageTag, std::strcspn(languageTag, "-")) + ".wikipedia.org";
  const std::string title = encode(query);
  std::string body;
  int code = send("GET", site + "/api/rest_v1/page/summary/" + title, {}, {}, body);
  JsonDocument doc;
  if (code == 200 && read(body, R"({"type":1,"title":1,"extract":1})", doc) &&
      !std::strcmp(doc["type"] | "", "standard")) {
    answer = {doc["title"] | "", doc["extract"] | ""};
    trimEnd(answer.text);
    if (!answer.text.empty()) return accepted(query, book, answer);
  } else if (code != 200 && code != 404) {
    return failure(code);
  }

  body.clear();
  doc.clear();
  code = send("GET",
              site +
                  "/w/api.php?action=query&format=json&formatversion=2&generator=search&gsrlimit=3&prop=extracts%7C"
                  "pageprops&ppprop=disambiguation&exintro=1&explaintext=1&exlimit=max&exchars=1200&gsrsearch=" +
                  title,
              {}, {}, body);
  if (code != 200) return failure(code);
  if (!read(body, R"({"query":{"pages":[{"title":1,"extract":1,"index":1,"pageprops":{"disambiguation":1}}]}})", doc))
    return Status::Failed;
  int best = 0;
  for (JsonObjectConst page : doc["query"]["pages"].as<JsonArrayConst>()) {
    const int rank = page["index"] | 99;
    if (page["pageprops"]["disambiguation"].is<const char*>() || (best && rank >= best)) continue;
    std::string text = page["extract"] | "";
    trimEnd(text);
    if (text.empty()) continue;
    best = rank;
    answer = {page["title"] | "", std::move(text)};
  }
  return best ? accepted(query, book, answer) : Status::NotFound;
}

Status explain(const Transport& send, const Passage& passage, const char* language, const std::string& key,
               const std::string& model, Answer& answer) {
  JsonDocument doc;
  doc["systemInstruction"]["parts"][0]["text"] =
      std::string(
          "You help someone who is reading a book. Say what the selected text means in its sentence and at this point "
          "in "
          "the story. If it is in another language, translate it first. If it names or alludes to a person, place, "
          "event or work, say briefly what that is. You may use what you know of the book, but only up to the reader's "
          "position. Never reveal or hint at anything that comes later. If you are not sure, say so. Use plain text "
          "without Markdown, at most 80 words, written in ") +
      language + ".";
  std::string prompt;
  const auto add = [&prompt](const char* label, const char* value) {
    if (*value) prompt.append(label).append(value) += '\n';
  };
  add("Book: ", passage.book);
  add("Author: ", passage.author);
  add("Chapter: ", passage.chapter);
  add("Reader's position: ", (std::to_string(passage.percent) + "% of the book").c_str());
  add("Text just before: ", passage.nearby.c_str());
  add("Sentence: ", passage.sentence);
  prompt.append("Selected text: ").append(passage.selection);
  doc["contents"][0]["role"] = "user";
  doc["contents"][0]["parts"][0]["text"] = prompt;
  std::string request;
  serializeJson(doc, request);

  std::string body;
  const int code =
      send("POST", "https://generativelanguage.googleapis.com/v1beta/models/" + encode(model) + ":generateContent",
           {{"x-goog-api-key", key}, {"Content-Type", "application/json"}}, request, body);
  if (code == 401 || code == 403 || (code == 400 && body.find("API_KEY_INVALID") != std::string::npos))
    return Status::KeyRejected;
  if (code == 404) return Status::ModelMissing;
  if (code != 200) return failure(code);

  doc.clear();
  if (!read(body, R"({"candidates":[{"content":{"parts":[{"text":1,"thought":1}]}}]})", doc)) return Status::Failed;
  std::string text;
  for (JsonObjectConst part : doc["candidates"][0]["content"]["parts"].as<JsonArrayConst>())
    if (!(part["thought"] | false)) text += part["text"] | "";
  for (size_t at; (at = text.find("**")) != std::string::npos;) text.erase(at, 2);
  trimEnd(text);
  if (text.empty()) return Status::Failed;
  answer = {passage.selection, std::move(text)};
  return Status::Ok;
}

}  // namespace onlinelookup
