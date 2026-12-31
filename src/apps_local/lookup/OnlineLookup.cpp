#include "OnlineLookup.h"

#include <ArduinoJson.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <initializer_list>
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

std::string withoutPossessive(std::string text) {
  for (const std::string_view ending : {"'s", "\u2019s"})
    if (text.size() > ending.size() && text.ends_with(ending)) text.resize(text.size() - ending.size());
  return text;
}

bool isWordByte(const char value) {
  const auto c = static_cast<unsigned char>(value);
  return c >= 0x80 || std::isalnum(c);
}

// A capitalised word inside a sentence is a name; at the start it could be any word.
bool isSingleName(const std::string& query, const std::string_view sentence) {
  if (!std::isupper(static_cast<unsigned char>(query[0])) || query.find_first_of(" \n") != std::string::npos)
    return false;
  const auto first = std::find_if(sentence.begin(), sentence.end(), isWordByte) - sentence.begin();
  return !sentence.substr(first).starts_with(query);
}

// "Lady Gwendolen" says no more about who is meant than "Gwendolen" does.
bool isTitledName(const std::string& query) {
  const size_t space = query.find(' ');
  if (space == std::string::npos || query.find(' ', space + 1) != std::string::npos ||
      !std::isupper(static_cast<unsigned char>(query[space + 1])))
    return false;
  const auto title = std::string_view(query).substr(0, space);
  constexpr std::string_view TITLES[] = {"Lady", "Lord", "Sir", "Mr",  "Mr.",    "Mrs",     "Mrs.",    "Miss", "Ms",
                                         "Ms.",  "Dame", "Dr",  "Dr.", "Doctor", "Captain", "Colonel", "Aunt", "Uncle"};
  return std::find(std::begin(TITLES), std::end(TITLES), title) != std::end(TITLES);
}

bool usesAsCommonWord(const std::string& text, std::string word) {
  word[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(word[0])));
  for (size_t at = 0; (at = text.find(word, at)) != std::string::npos; at += word.size())
    if ((!at || !isWordByte(text[at - 1])) && !isWordByte(text[at + word.size()])) return true;
  return false;
}

bool opensWith(const std::string& text, const std::initializer_list<const char*> kinds) {
  auto opening = text.substr(0, 250);
  std::transform(opening.begin(), opening.end(), opening.begin(),
                 [](const unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return std::any_of(kinds.begin(), kinds.end(),
                     [&](const char* kind) { return opening.find(kind) != std::string::npos; });
}

// Lists introduce their entries with a colon, which the plain text runs into the first entry.
bool isListPage(const std::string& text) {
  const size_t colon = text.find(':');
  if (colon != std::string::npos && colon < 250 &&
      (colon + 1 == text.size() || text[colon + 1] == '\n' ||
       std::isupper(static_cast<unsigned char>(text[colon + 1]))))
    return true;
  return opensWith(text, {"given name", "surname", "family name", " is a name", "may refer to", "can refer to"});
}

// An ordinary word sharing its title with a game, a band or a town is not about them.
bool isNamesake(const std::string& query, const std::string& about) {
  return std::islower(static_cast<unsigned char>(query[0])) && query.find_first_of(" \n") == std::string::npos &&
         opensWith(about, {"video game", "song by", "single by", "album by", "studio album", "novel by",
                           "film directed", " film by", "television series", "tv series", "rock band", "pop band",
                           "metal band", "punk band", "musical group", "manga series", "village in", "town in"});
}

// Bands and songs named after a character mention the book too.
bool isMusicAct(const std::string& text) {
  size_t start = std::string::npos;
  for (const char* verb : {" is a", " are a", " was a", " were a"}) start = std::min(start, text.find(verb));
  if (start == std::string::npos) return false;
  size_t end = text.size();
  for (const char* stop : {" from ", " formed ", " based ", " of ", " by ", " who ", ",", "."})
    end = std::min(end, text.find(stop, start));
  const auto kind = std::string_view(text).substr(start, end - start);
  return kind.ends_with(" band") || kind.ends_with(" duo") || kind.ends_with(" group") || kind.ends_with(" song") ||
         kind.ends_with(" album");
}

bool containsWords(const std::string_view text, const std::string_view words, size_t minimum) {
  const std::string plain = plainTitle(text);
  size_t count = 0;
  for (size_t at = 0; at < words.size();) {
    const size_t end = std::min(words.find_first_of(" -\n", at), words.size());
    const auto word = plainTitle(words.substr(at, end - at));
    if (!word.empty() && plain.find(word) == std::string::npos) return false;
    count += !word.empty();
    at = end + 1;
  }
  return count >= minimum;
}

bool sameSubject(const std::string& query, const std::string& title) {
  if (query.find_first_of(" \n") == std::string::npos) return plainTitle(query) == plainTitle(title);
  return containsWords(title, query, 1) || containsWords(query, std::string_view(title).substr(0, title.find(" (")), 2);
}

// Characters often redirect to the book's own article, which says nothing about them.
bool isBookArticle(const std::string& query, const char* book, const std::string& title) {
  const auto plain = plainTitle(title);
  return !plain.empty() && plain == plainTitle(book) && plain != plainTitle(query);
}

// People with a shared name are told apart by the book: Wikipedia articles on them often mention it.
std::string searchFromBook(const std::string& name, const Passage& passage) {
  std::string_view book = passage.book, author = passage.author;
  book = book.substr(0, book.find_first_of(":;(\""));
  while (book.ends_with(' ')) book.remove_suffix(1);
  author = author.substr(0, author.find_first_of(",;&\""));
  while (author.ends_with(' ')) author.remove_suffix(1);
  author.remove_prefix(author.rfind(' ') + 1);
  if (book.empty() || author.empty()) return {};
  return "intitle:\"" + name + "\" \"" + std::string(book) + "\" " + std::string(author);
}

}  // namespace

Status wikipedia(const Transport& send, const Passage& passage, const char* languageTag, Answer& answer) {
  const std::string query = withoutPossessive(passage.selection);
  const bool name = isSingleName(query, passage.sentence) || isTitledName(query);
  const std::string site = "https://" + std::string(languageTag, std::strcspn(languageTag, "-")) + ".wikipedia.org";
  const std::string title = encode(query);
  std::string body;
  int code = send("GET", site + "/api/rest_v1/page/summary/" + title, {}, {}, body);
  JsonDocument doc;
  if (code == 200 && read(body, R"({"type":1,"title":1,"extract":1,"description":1})", doc) &&
      !std::strcmp(doc["type"] | "", "standard")) {
    answer = {doc["title"] | "", doc["extract"] | ""};
    trimEnd(answer.text);
    if (isBookArticle(query, passage.book, answer.title)) return Status::OnlyBook;
    if (!answer.text.empty() && !isListPage(answer.text) && !(name && usesAsCommonWord(answer.text, query)) &&
        !isNamesake(query, std::string(doc["description"] | "") + "\n" + answer.text))
      return Status::Ok;
    answer.text.clear();
    if (!name && query.find_first_of(" \n") == std::string::npos) return Status::NotFound;
  } else if (code != 200 && code != 404) {
    return failure(code);
  }
  const std::string search = name ? searchFromBook(query, passage) : query;
  if (search.empty()) return Status::NotFound;

  body.clear();
  doc.clear();
  code = send("GET",
              site +
                  "/w/api.php?action=query&format=json&formatversion=2&generator=search&gsrlimit=3&prop=extracts%7C"
                  "pageprops&ppprop=disambiguation&exintro=1&explaintext=1&exlimit=max&exchars=1200&gsrsearch=" +
                  encode(search),
              {}, {}, body);
  if (code != 200) return failure(code);
  if (!read(body, R"({"query":{"pages":[{"title":1,"extract":1,"index":1,"pageprops":{"disambiguation":1}}]}})", doc))
    return Status::Failed;
  int best = 0;
  bool book = false;
  for (JsonObjectConst page : doc["query"]["pages"].as<JsonArrayConst>()) {
    const int rank = page["index"] | 99;
    if (page["pageprops"]["disambiguation"].is<const char*>() || (best && rank >= best)) continue;
    std::string text = page["extract"] | "";
    trimEnd(text);
    std::string found = page["title"] | "";
    const bool aboutBook = isBookArticle(query, passage.book, found);
    book |= aboutBook;
    if (text.empty() || aboutBook || !(name ? containsWords(found, query, 1) : sameSubject(query, found)) ||
        found.starts_with("List of ") || isListPage(text) || isNamesake(query, text) || (name && isMusicAct(text))) {
      if (answer.title.empty()) answer.title = std::move(found);
      continue;
    }
    best = rank;
    answer = {std::move(found), std::move(text)};
  }
  return best ? Status::Ok : book ? Status::OnlyBook : Status::NotFound;
}

Status explain(const Transport& send, const Passage& passage, const char* language, const std::string& key,
               const std::string& model, Answer& answer) {
  JsonDocument doc;
  doc["systemInstruction"]["parts"][0]["text"] =
      std::string(
          "You help someone who is reading a book. Explain the selected text as the author uses it at this point in "
          "the story. If it is in another language, translate it first. Then do only what fits:\n"
          "- A word or phrase: give the one meaning it has in this sentence. If it is a helping verb or another "
          "small grammatical word, say what it does there, as in \"shows that the knowing came before the other "
          "events\".\n"
          "- A thing or place in the story: say what it is, and nothing about what has happened with it or because "
          "of it.\n"
          "- The name of a character: say who they are, then add one trait shown by the text provided or by the "
          "story so far, such as their looks, a habit or their temperament. Leave the trait out only if you know of "
          "none.\n"
          "- A real person, place, event or work: say briefly what it is.\n"
          "- A longer passage: say what it means.\n"
          "For the book's own characters and events, rely only on the text provided and on what has certainly been "
          "told before the reader's position. Do not describe characters who are not named in the selected text. Do "
          "not retell the plot. Never say what happens to a character, and leave out anything that might come later. "
          "Do not say that something was left out. If you are not sure, say so. Begin with the meaning itself, like "
          "a dictionary or a footnote. Never mention the sentence, passage, context, text or selection, so no "
          "phrases such as \"in this sentence\", \"here\" or \"in this context\". Use plain text without Markdown, "
          "at most 80 words, written in ") +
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
  if (code < 0) answer.text = body;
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
