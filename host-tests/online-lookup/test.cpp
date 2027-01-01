#include <cassert>
#include <cstdio>
#include <deque>

#include "apps_local/lookup/NearbyText.h"
#include "apps_local/lookup/OnlineLookup.h"

using namespace onlinelookup;

struct Reply {
  int code;
  std::string body;
};

static std::deque<Reply> replies;
static std::vector<std::string> urls;
static std::string sentBody;
static std::string named;
static Headers sentHeaders;

static const Transport fake = [](const char*, const std::string& url, const Headers& headers, const std::string& body,
                                 std::string& out) {
  urls.push_back(url);
  sentBody = body;
  sentHeaders = headers;
  const auto reply = replies.front();
  replies.pop_front();
  out = reply.body;
  return reply.code;
};

static Status wiki(std::deque<Reply> script, Answer& answer, const std::string& query = "caf\xC3\xA9 & tea",
                   const char* sentence = "", const char* author = "", const std::string& key = {}) {
  replies = std::move(script);
  urls.clear();
  named.clear();
  return wikipedia(fake, {query, sentence, "The Picture of Dorian Gray: A Novel", author, "", "", 0}, "pt-BR", key,
                   "some-model", answer, named);
}

static Status ask(Reply reply, Answer& answer) {
  replies = {std::move(reply)};
  const std::string selection = "kick the \"bucket\"";
  return explain(fake, {selection, "He will kick the \"bucket\".", "Book", "", "Two", "He was ill.", 43}, "English",
                 "key", "some-model", answer);
}

int main() {
  Answer a;
  assert(wiki({{200, R"({"type":"standard","title":"Tea","extract":"A drink.\n"})"}}, a) == Status::Ok);
  assert(a.title == "Tea" && a.text == "A drink.");
  assert(urls.size() == 1 && urls[0] == "https://pt.wikipedia.org/api/rest_v1/page/summary/caf%C3%A9%20%26%20tea");

  const std::string found =
      R"json({"query":{"pages":[{"index":1,"title":"Mercury","extract":"x","pageprops":{"disambiguation":""}},)json"
      R"json({"index":3,"title":"Freddie","extract":"Singer."},)json"
      R"json({"index":2,"title":"Mercury (planet)","extract":"First planet."}]}})json";
  assert(wiki({{200, R"({"type":"disambiguation","title":"Mercury","extract":"x"})"}, {200, found}}, a, "mercury") ==
         Status::Ok);
  assert(a.title == "Mercury (planet)" && urls.size() == 2);
  assert(wiki({{404, "{}"}, {200, found}}, a, "mercury") == Status::Ok);
  assert(wiki({{404, "{}"}, {200, found}}, a, "quicksilver") == Status::NotFound);
  const Reply cecil{
      200,
      R"json({"query":{"pages":[{"index":1,"title":"Lady Gwendolen Cecil","extract":"An English author."}]}})json"};
  assert(wiki({{404, "{}"}, cecil}, a, "Lady Gwendolen", "Lady Gwendolen left.", "Oscar Wilde") == Status::Ok);
  assert(urls[1].find("intitle%3A%22Lady%20Gwendolen%22%20%22The%20Picture") != std::string::npos);
  assert(wiki({{404, "{}"}, cecil}, a, "Gwendolen Cecil", "Gwendolen Cecil left.", "Oscar Wilde") == Status::Ok);
  assert(urls[1].find("intitle") == std::string::npos);
  const auto billy = [&a](const char* text) {
    return wiki({{404, "{}"},
                 {200, R"json({"query":{"pages":[{"index":1,"title":"Billy Pilgrim (duo)","extract":")json" +
                           std::string(text) + "\"}]}}"}},
                a, "Billy", "So Billy sat.", "Kurt Vonnegut");
  };
  assert(billy("Billy Pilgrim is an American folk rock duo based in Atlanta.") == Status::NotFound);
  assert(billy("Billy Pilgrim were a folk rock band from Atlanta.") == Status::NotFound);
  assert(billy("Billy Pilgrim was a singer of the rock band Queen.") == Status::Ok);
  assert(wiki({{404, "{}"}}, a, "Mercury", "He saw Mercury.") == Status::NotFound);

  const Reply herb{200, R"({"type":"standard","title":"Basil","extract":"Basil, or great basil, is a herb."})"};
  assert(wiki({herb}, a, "Basil", "\"No,\" said Basil.") == Status::NotFound);
  assert(wiki({herb}, a, "Basil's", "He took Basil's hand.") == Status::NotFound);
  assert(wiki({herb}, a, "basil", "He ate basil.") == Status::Ok);
  assert(wiki({herb}, a, "Basil", "\"Basil is a herb.") == Status::Ok);
  const Reply given{200, R"({"type":"standard","title":"Henry","extract":"Henry is a masculine given name."})"};
  assert(wiki({given}, a, "Henry", "Ask Henry.") == Status::NotFound);
  const Reply names{
      200,
      R"json({"type":"standard","title":"Weary","extract":"Weary is a name, and may refer to:Weary Clyburn"})json"};
  assert(wiki({names}, a, "Weary", "In life, Weary ran.") == Status::NotFound);
  assert(wiki({names}, a, "weary") == Status::NotFound && a.title == "Weary" && a.text.empty());
  const Reply game{200, R"json({"type":"standard","title":"Clonk","description":"Video game series",)json"
                        R"json("extract":"Clonk is a series."})json"};
  assert(wiki({game}, a, "clonk", "It hit with a clonk.") == Status::NotFound);
  assert(wiki({game}, a, "Clonk", "They played Clonk.") == Status::Ok);
  const Reply chess{200, R"json({"type":"standard","title":"Chess","description":"Strategy board game",)json"
                         R"json("extract":"Chess is a board game for two players."})json"};
  assert(wiki({chess}, a, "chess", "They played chess.") == Status::Ok);
  const Reply people{
      200, R"json({"query":{"pages":[{"index":1,"title":"The Picture of Dorian Gray","extract":"A novel."},)json"
           R"json({"index":2,"title":"Th\u00e9ophile Gautier","extract":"A French poet."}]}})json"};
  assert(wiki({{404, "{}"}, people}, a, "Gautier", "It was Gautier's.", "Oscar Wilde") == Status::Ok);
  assert(a.title == "Th\u00e9ophile Gautier" && urls[1].ends_with("gsrsearch=intitle%3A%22Gautier%22%20%22The%20Picture"
                                                                  "%20of%20Dorian%20Gray%22%20Wilde"));
  assert(wiki({herb, people}, a, "Basil", "Said Basil.", "Wilde, Oscar") == Status::OnlyBook);
  const Reply platoon{200, R"json({"type":"standard","title":"Platoon","description":"Military unit",)json"
                           R"json("extract":"A platoon is a unit that is part of a company."})json"};
  assert(wiki({platoon}, a, "platoon", "The platoon slept.") == Status::Ok);
  const Reply city{200, R"({"type":"standard","title":"London","extract":"London is the capital of England."})"};
  assert(wiki({city}, a, "London", "She left London.") == Status::Ok);
  assert(wiki({{404, "{}"}, {200, R"({"batchcomplete":true})"}}, a) == Status::NotFound);
  assert(wiki({{404, "{}"}, {200, "not json"}}, a) == Status::Failed);
  assert(wiki({{429, ""}}, a) == Status::Busy);
  assert(wiki({{transportError(Status::Cancelled), ""}}, a) == Status::Cancelled);
  assert(wiki({{transportError(Status::LowMemory), ""}}, a) == Status::LowMemory);

  const auto page = [](const char* title, const char* text) {
    return Reply{200, std::string(R"({"type":"standard","title":")") + title + R"(","extract":")" + text + "\"}"};
  };
  const Reply none{200, R"({"batchcomplete":true})"};
  assert(wiki({page("Marcian", "Marcian was emperor."), none}, a, "Marcianus", "Then of Marcianus.", "A B") ==
         Status::NotFound);
  assert(wiki({page("Cicero", "Cicero, or Tully, was a consul.")}, a, "Tully", "As Tully said.") == Status::Ok);
  assert(wiki({page("Epistle to Diognetus", "A letter."), none}, a, "Diognetus", "From Diognetus.", "A B") ==
         Status::NotFound);
  assert(wiki({page("Marcus Cornelius Fronto", "A Roman.")}, a, "Fronto", "From Fronto I learned.") == Status::Ok);
  assert(wiki({page("Sextus", "Sextus is an ancient Roman praenomen."), none}, a, "Sextus", "From Sextus.", "A B") ==
         Status::NotFound);
  assert(wiki({page("Patrician (ancient Rome)", "The patricians were ruling families.")}, a, "Patricians",
              "Those called Patricians.") == Status::Ok);
  const Reply shores{
      200, R"({"query":{"pages":[{"index":1,"title":"Pine Knoll Shores, North Carolina","extract":"A town."}]}})"};
  assert(wiki({{404, "{}"}, shores}, a, "Pine Knoll", "At Pine Knoll.") == Status::NotFound);
  assert(wiki({page("Pine Knoll Shores, North Carolina", "A town."), shores}, a, "Pine Knoll", "At Pine Knoll.") ==
         Status::NotFound);
  const Reply general{200, R"({"query":{"pages":[{"index":1,"title":"The Picture of Dorian Gray","extract":"x"},)"
                           R"({"index":2,"title":"Sun Tzu","extract":"A general."}]}})"};
  assert(wiki({{404, "{}"}, general}, a, "Sun Tz\u01d4", "Sun Tz\u01d4 stands.") == Status::Ok && a.title == "Sun Tzu");

  const Reply novel{200,
                    R"json({"type":"standard","title":"The Picture of Dorian Gray (novel)","extract":"A novel."})json"};
  assert(wiki({novel}, a, "Basil Hallward") == Status::OnlyBook);
  assert(wiki({novel}, a, "the picture of Dorian Gray") == Status::Ok);
  assert(wiki({{200, R"({"type":"disambiguation","title":"Sibyl Vane","extract":"x"})"},
               {200, R"({"query":{"pages":[{"index":1,"title":"The Picture of Dorian Gray","extract":"A novel."}]}})"}},
              a, "Sibyl Vane") == Status::OnlyBook);

  assert(ask({200, R"({"candidates":[{"content":{"parts":[{"text":"hidden","thought":true},{"text":"**To"},)"
                   R"({"text":" die.**\n"}]}}]})"},
             a) == Status::Ok);
  assert(a.text == "To die.");
  for (const char* repeated : {"Kick the \\\"bucket\\\": to die.", "kick the \\\"bucket\\\" means to die."}) {
    assert(ask({200, std::string(R"({"candidates":[{"content":{"parts":[{"text":")") + repeated + "\"}]}}]}"}, a) ==
           Status::Ok);
    assert(a.text == "to die.");
  }
  assert(urls.back() == "https://generativelanguage.googleapis.com/v1beta/models/some-model:generateContent");
  assert(sentHeaders[0].second == "key" && urls.back().find("key") == std::string::npos);
  assert(sentBody.find(R"(Selected text: kick the \"bucket\")") != std::string::npos);
  assert(ask({200, R"({"promptFeedback":{"blockReason":"SAFETY"}})"}, a) == Status::Failed);
  assert(ask({400, R"({"error":{"details":[{"reason":"API_KEY_INVALID"}]}})"}, a) == Status::KeyRejected);
  assert(ask({400, "{}"}, a) == Status::Failed);
  assert(ask({403, "{}"}, a) == Status::KeyRejected);
  assert(ask({404, "{}"}, a) == Status::ModelMissing);
  assert(ask({429, "{}"}, a) == Status::Busy);
  assert(ask({503, "{}"}, a) == Status::Busy);
  assert(sentBody.find(
             R"(Book: Book\nChapter: Two\nReader's position: 43% of the book\nText just before: He was ill.\n)") !=
         std::string::npos);

  const auto reply = [](const char* title) {
    return Reply{200, std::string(R"({"candidates":[{"content":{"parts":[{"text":")") + title + "\"}]}}]}"};
  };
  const auto lookUp = [&](std::deque<Reply> script, const char* query) {
    return wiki(std::move(script), a, query, "He met Sextus.", "A B", "key");
  };
  const auto philosopher = page("Sextus of Chaeronea", "Sextus of Chaeronea was a Stoic philosopher.");
  assert(lookUp({reply("\\\"Sextus of Chaeronea\\\"\\n"), philosopher}, "Sextus") == Status::Ok);
  assert(a.title == "Sextus of Chaeronea" && named == a.title && urls.size() == 2);
  assert(urls[1] == "https://pt.wikipedia.org/api/rest_v1/page/summary/Sextus%20of%20Chaeronea");
  assert(sentHeaders.empty() && sentBody.empty());
  assert(lookUp({reply("NONE")}, "Tandasis") == Status::NotFound && urls.size() == 1);
  assert(lookUp({reply("BOOK")}, "Basil") == Status::OnlyBook && urls.size() == 1);
  assert(lookUp({reply("Dorian"), novel}, "Basil") == Status::OnlyBook);
  assert(lookUp({{429, "{}"}, philosopher}, "Sextus of Chaeronea") == Status::Ok && named == "HTTP 429");
  assert(lookUp({{403, "{}"}, philosopher}, "Sextus of Chaeronea") == Status::Ok);
  assert(lookUp({reply("Made up"), {404, "{}"}}, "Catulus") == Status::NotFound && urls.size() == 2);
  assert(lookUp({reply("Sextus"), {200, R"({"type":"disambiguation","title":"Sextus","extract":"x"})"}}, "Sextus") ==
         Status::NotFound);
  assert(lookUp({reply("Androgyny"), {transportError(Status::Failed), ""}}, "androgyne") == Status::Failed);
  assert(lookUp({reply("BOOK")}, "androgyne") == Status::NotFound && urls.size() == 1);
  assert(lookUp({{transportError(Status::Cancelled), ""}}, "Sextus") == Status::Cancelled && urls.size() == 1);

  assert(wiki({{200, R"({"type":"standard","title":"Château d'If","extract":"A fortress."})"}}, a, "Château d’If") ==
         Status::Ok);
  assert(urls[0].ends_with("/Ch%C3%A2teau%20d%27If"));

  assert(ask({200, R"({"candidates":[{"content":{"parts":[{"text":"Dies."}]}}]})"}, a) == Status::Ok);
  const size_t closing = sentBody.find("Selected text: kick the \\\"bucket\\\"\\n\\nFirst decide");
  assert(closing != std::string::npos && sentBody.find("has read only 43% of it", closing) != std::string::npos);

  std::vector<NearbyWord> words{{9, 13, "tion", false, false},
                                {0, 3, "One", false, true},
                                {4, 9, "defini-", true, false},
                                {14, 17, "two", false, true},
                                {17, 18, ".", false, false}};
  std::string text;
  appendWords(words, text);
  assert(text == "One definition\ntwo.");
  keepTail(text, 100);
  assert(text.size() == 19);
  keepTail(text, 8);
  assert(text == "two.");
  puts("PASS online lookup");
}
