#include "OnlineLookup.h"

#include <ArduinoJson.h>
#include <LibraryText.h>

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
  auto plain = library::fold(title.substr(0, title.find_first_of(":;(")));
  std::erase_if(plain, [](const unsigned char c) { return c < 0x80 && !std::isalnum(c); });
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
  return opensWith(
      text, {"given name", "surname", "family name", "roman praenomen", " is a name", "may refer to", "can refer to"});
}

// An ordinary word sharing its title with a game, a band or a town is not about them.
bool isNamesake(const std::string& query, const std::string& about) {
  return std::islower(static_cast<unsigned char>(query[0])) && query.find_first_of(" \n") == std::string::npos &&
         opensWith(about, {"video game", "song by", "single by", "album by", "studio album", "novel by",
                           "film directed", " film by", "television series", "tv series", "rock band", "pop band",
                           "metal band", "punk band", "musical group", "manga series", "village in", "town in"});
}

bool isPluralOf(const std::string& query, const std::string& title) {
  return plainTitle(query) == plainTitle(title) + "s";
}

// "Marcianus" leads to the emperor Marcian, and "Diognetus" to a letter addressed to one.
bool isOtherSubject(const std::string& name, const std::string& title, const std::string& text) {
  if (isPluralOf(name, title)) return false;
  if (plainTitle(title).find(plainTitle(name)) == std::string::npos) return text.find(name) == std::string::npos;
  const auto before = std::string_view(title).substr(0, std::min(title.find(name), title.size()));
  return before.size() < title.size() &&
         (before.find(" of ") != std::string_view::npos || before.find(" to ") != std::string_view::npos);
}

// "Pine Knoll" is not "Pine Knoll Shores".
bool isLongerName(const std::string& query, const std::string& title) {
  const size_t last = query.rfind(' ');
  return last != std::string::npos && std::isupper(static_cast<unsigned char>(query[0])) &&
         std::isupper(static_cast<unsigned char>(query[last + 1])) && title.starts_with(query + ' ') &&
         title[query.size() + 1] != '(';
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

Status generate(const Transport& send, const std::string& instructions, const Passage& passage, const std::string& key,
                const std::string& model, std::string& text, const std::string& closing = {}) {
  JsonDocument doc;
  doc["systemInstruction"]["parts"][0]["text"] = instructions;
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
  prompt.append("Selected text: ").append(passage.selection).append(closing);
  doc["contents"][0]["role"] = "user";
  doc["contents"][0]["parts"][0]["text"] = prompt;
  std::string request;
  serializeJson(doc, request);

  std::string body;
  const int code =
      send("POST", "https://generativelanguage.googleapis.com/v1beta/models/" + encode(model) + ":generateContent",
           {{"x-goog-api-key", key}, {"Content-Type", "application/json"}}, request, body);
  if (code != 200) text = code < 0 ? body : "HTTP " + std::to_string(code);
  if (code == 401 || code == 403 || (code == 400 && body.find("API_KEY_INVALID") != std::string::npos))
    return Status::KeyRejected;
  if (code == 404) return Status::ModelMissing;
  if (code != 200) return failure(code);

  doc.clear();
  if (!read(body, R"({"candidates":[{"content":{"parts":[{"text":1,"thought":1}]}}]})", doc)) return Status::Failed;
  for (JsonObjectConst part : doc["candidates"][0]["content"]["parts"].as<JsonArrayConst>())
    if (!(part["thought"] | false)) text += part["text"] | "";
  for (size_t at; (at = text.find("**")) != std::string::npos;) text.erase(at, 2);
  trimEnd(text);
  return text.empty() ? Status::Failed : Status::Ok;
}

Status nameArticle(const Transport& send, const Passage& passage, const std::string& site, const std::string& key,
                   const std::string& model, std::string& named) {
  const auto status = generate(
      send,
      "Someone reading a book selected some text and wants the Wikipedia article about it. Work out who or what the "
      "selected text means at this point in the book, then reply with the exact title of the article about that "
      "subject on " +
          site +
          ", and nothing else.\n"
          "- For a real person, place, event, work, idea or figure from myth, name the article on that very one, not "
          "on a namesake, on the name itself or on something merely related.\n"
          "- For an ordinary word, however rare, name the article on the thing or idea it means there, if there is "
          "one, and never reply BOOK.\n"
          "- For a longer phrase, name the article on the main person, place or thing it refers to.\n"
          "- For a character, place or thing from the book's own story, name its article only if it has one to "
          "itself. Otherwise reply BOOK, and never name the article on the book, its series, an adaptation or a "
          "list.\n"
          "- If you know of no such article or cannot tell who or what is meant, reply NONE. A wrong article is "
          "worse than none.",
      passage, key, model, named);
  if (status != Status::Ok) return status;
  named.resize(std::min(named.find('\n'), named.size()));
  std::erase(named, '"');
  trimEnd(named);
  if (named == "BOOK" && !std::islower(static_cast<unsigned char>(passage.selection[0]))) return Status::OnlyBook;
  return named == "NONE" || named == "BOOK" ? Status::NotFound : Status::Ok;
}

}  // namespace

Status wikipedia(const Transport& send, const Passage& passage, const char* languageTag, const std::string& key,
                 const std::string& model, Answer& answer, std::string& named) {
  std::string query = withoutPossessive(passage.selection);
  const bool name = isSingleName(query, passage.sentence) || isTitledName(query);
  for (size_t at; (at = query.find("\u2019")) != std::string::npos;) query.replace(at, 3, "'");
  const std::string site = "https://" + std::string(languageTag, std::strcspn(languageTag, "-")) + ".wikipedia.org";
  std::string body;
  JsonDocument doc;
  int code;
  const auto summary = [&](const std::string& title) {
    body.clear();
    code = send("GET", site + "/api/rest_v1/page/summary/" + encode(title), {}, {}, body);
    if (code != 200 || !read(body, R"({"type":1,"title":1,"extract":1,"description":1})", doc) ||
        std::strcmp(doc["type"] | "", "standard"))
      return false;
    answer = {doc["title"] | "", doc["extract"] | ""};
    trimEnd(answer.text);
    return true;
  };
  if (!key.empty()) {
    const auto status = nameArticle(send, passage, site.substr(8), key, model, named);
    if (status == Status::NotFound || status == Status::OnlyBook || status == Status::Cancelled) return status;
    if (status == Status::Ok) {
      if (!summary(named)) return code == 200 || code == 404 ? Status::NotFound : failure(code);
      if (isBookArticle(query, passage.book, answer.title)) return Status::OnlyBook;
      return answer.text.empty() || answer.title.starts_with("List of ") || isListPage(answer.text) ? Status::NotFound
                                                                                                    : Status::Ok;
    }
  }
  if (summary(query)) {
    if (isBookArticle(query, passage.book, answer.title)) return Status::OnlyBook;
    const bool wrongName = name && ((!isPluralOf(query, answer.title) && usesAsCommonWord(answer.text, query)) ||
                                    isOtherSubject(query, answer.title, answer.text));
    if (!answer.text.empty() && !isListPage(answer.text) && !wrongName && !isLongerName(query, answer.title) &&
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
        found.starts_with("List of ") || isListPage(text) || isNamesake(query, text) ||
        (name ? isMusicAct(text) || isOtherSubject(query, found, text) : isLongerName(query, found))) {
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
  const std::string instructions =
      std::string(
          "You help someone who is reading a book and wants to understand it better. Explain the selected text as "
          "the author uses it at this point. If it is in another language, translate it first. Then do what fits:\n"
          "- An ordinary word or short phrase: give the one meaning it has in this sentence, for the selected words "
          "alone and not joined with the words around them: for \"haste\" in \"without haste\", explain haste, not "
          "its absence. If a translation or explanation stands near it, that is its meaning, so open with that. Then "
          "say what it adds, such as its tone, what it implies or why the author would choose it. Two to four "
          "sentences. For a helping verb or "
          "another small grammatical word, one sentence on what it does there is enough.\n"
          "- A real person, place, event, work or idea, or a figure from myth: say what it is, then give the "
          "substance a curious reader would want. For a person, that is when they lived, what they did or taught, "
          "and why they mattered; for the rest, the background and why it is significant. End with how it bears on "
          "this point in the book, such as what the author owes to that person or why the comparison is apt. 100 to "
          "180 words in two or three short paragraphs. Tell people with similar names apart by spelling, by period and "
          "by who else is named nearby. Where little is known, or it is not certain who is meant, say so and keep it "
          "shorter "
          "instead of guessing.\n"
          "- The name of a character in a story: say who they are, how they stand to the other characters, and what "
          "they are like, from looks, habits and temperament shown so far. Two to five sentences.\n"
          "- A thing or place in a story: say what it is and what it is like, and nothing about what has happened "
          "with it or because of it. One to three sentences.\n"
          "- A longer phrase or passage: restate all of it in plain words, from its beginning to its end. Then "
          "explain the names, allusions and ideas in it, and what the author is getting at. Up to 180 words.\n"
          "Of a story's own characters and events, tell only what the reader knows by this point. Do not describe "
          "characters who are not named in the selected text. Do "
          "not retell the plot. Never say what happens to a character, and leave out anything that might come later. "
          "Do not say that something was left out. Notes and introductions that speak of the author by name are by "
          "someone else, so do not credit the author with their wording. State only facts you are sure of. Begin with "
          "the meaning itself, like a dictionary or a footnote, and do not repeat the selected text first. Never "
          "mention the sentence, "
          "passage, context, text or selection, so no phrases such as \"in this sentence\", \"here\" or \"in this "
          "context\"; name the author or the characters instead. Use plain text without Markdown, with an empty line "
          "between paragraphs, written in ") +
      language + ".";
  const std::string closing =
      "\n\nFirst decide which kind of text was selected. If it is a real person, place, event, work or idea, a figure "
      "from history or myth, a foreign phrase or an ordinary word, explain it fully from your own knowledge, with the "
      "background and dates the lines above do not give. Only if it is a character, place or thing invented for this "
      "story, the reader has read only " +
      std::to_string(passage.percent) +
      "% of it and must not learn anything new about the plot from you. Say in your own words who or what it is, how "
      "it stands to the others and what it is like. Use the lines above, and add only what the story makes plain when "
      "it first introduces them, such as their work, looks and manner. Unless the lines above state it, never mention "
      "anyone's secrets, parentage, past, injuries, motives, loves, crimes, defeats, victories or death, nor anything "
      "they will do.";
  std::string text;
  const auto status = generate(send, instructions, passage, key, model, text, closing);
  if (status != Status::Ok) {
    answer.text = std::move(text);
    return status;
  }
  for (const std::string_view opening : {": ", " means "}) {
    const size_t length = std::strlen(passage.selection.c_str()) + opening.size();
    if (text.size() > length && text.compare(length - opening.size(), opening.size(), opening) == 0 &&
        plainTitle(std::string_view(text).substr(0, length - opening.size())) == plainTitle(passage.selection))
      text.erase(0, length);
  }
  if (text.empty()) return Status::Failed;
  answer = {passage.selection, std::move(text)};
  return Status::Ok;
}

}  // namespace onlinelookup
