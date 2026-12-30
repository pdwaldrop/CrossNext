#include <cassert>
#include <cstdio>
#include <deque>

#include "apps_local/lookup/OnlineLookup.h"

using namespace onlinelookup;

struct Reply {
  int code;
  std::string body;
};

static std::deque<Reply> replies;
static std::vector<std::string> urls;
static std::string sentBody;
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

static Status wiki(std::deque<Reply> script, Answer& answer, const std::string& query = "caf\xC3\xA9 & tea") {
  replies = std::move(script);
  urls.clear();
  return wikipedia(fake, query, "pt-BR", answer);
}

static Status ask(Reply reply, Answer& answer) {
  replies = {std::move(reply)};
  const std::string selection = "kick the \"bucket\"";
  return explain(fake, {selection, "He will kick the \"bucket\".", "Book"}, "English", "key", "some-model", answer);
}

int main() {
  Answer a;
  assert(wiki({{200, R"({"type":"standard","title":"Tea","extract":"A drink.\n"})"}}, a) == Status::Ok);
  assert(a.title == "Tea" && a.text == "A drink.");
  assert(urls.size() == 1 && urls[0] == "https://pt.wikipedia.org/api/rest_v1/page/summary/caf%C3%A9%20%26%20tea");

  const std::string found =
      R"({"query":{"pages":[{"index":1,"title":"Mercury","extract":"may mean","pageprops":{"disambiguation":""}},)"
      R"({"index":3,"title":"Freddie","extract":"Singer."},{"index":2,"title":"Planet","extract":"First planet."}]}})";
  assert(wiki({{200, R"({"type":"disambiguation","title":"Mercury","extract":"x"})"}, {200, found}}, a) == Status::Ok);
  assert(a.title == "Planet" && urls.size() == 2);
  assert(wiki({{404, "{}"}, {200, found}}, a) == Status::Ok);
  assert(wiki({{404, "{}"}, {200, R"({"batchcomplete":true})"}}, a) == Status::NotFound);
  assert(wiki({{404, "{}"}, {200, "not json"}}, a) == Status::Failed);
  assert(wiki({{429, ""}}, a) == Status::Busy);
  assert(wiki({{transportError(Status::Cancelled), ""}}, a) == Status::Cancelled);
  assert(wiki({{transportError(Status::LowMemory), ""}}, a) == Status::LowMemory);

  assert(ask({200, R"({"candidates":[{"content":{"parts":[{"text":"hidden","thought":true},{"text":"**To"},)"
                   R"({"text":" die.**\n"}]}}]})"},
             a) == Status::Ok);
  assert(a.text == "To die.");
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
  puts("PASS online lookup");
}
