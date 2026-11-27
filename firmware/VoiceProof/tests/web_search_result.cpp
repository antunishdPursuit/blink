#include "WebSearchResult.hpp"
#include <cassert>
#include <fstream>
#include <string>

int main(int argc, char **argv) {
  using web_search::Text;
  constexpr auto valid = R"json({"status":"completed","output":[
    {"type":"web_search_call","status":"completed"},
    {"type":"message","role":"assistant","content":[{"type":"output_text",
    "text":"Judge led Yankees jersey sales. ([MLB](https://www.mlb.com/players))",
    "annotations":[{"type":"url_citation","start_index":32,"url":"https://www.mlb.com/players"}]}]}]})json";
  char summary[241]{}, source[385]{};
  auto parse = [&](const char *text, size_t size) {
    return web_search::select_result(text, size, summary, sizeof(summary), source, sizeof(source));
  };
  assert(parse(valid, std::strlen(valid) + 1));
  assert(Text(summary) == "Judge led Yankees jersey sales.");
  assert(Text(source) == "https://www.mlb.com/players");

  auto modified = [&](Text old, Text replacement) {
    std::string doc(valid);
    doc.replace(doc.find(old), old.size(), replacement);
    return parse(doc.c_str(), doc.size() + 1);
  };
  assert(!modified("web_search_call", "tool_call"));
  assert(!modified("url_citation", "plain_url"));
  assert(!modified("completed", "incomplete"));
  assert(!modified("start_index\":32", "start_index\":500"));
  assert(!modified("url\":\"https://www.mlb.com/players", "url\":\"http://www.mlb.com/players"));
  assert(!modified("url\":\"https://www.mlb.com/players", "url\":\"https://mlb.com@other.example/"));
  assert(!modified("url\":\"https://www.mlb.com/players", "url\":\"javascript:showPhoto()"));
  assert(!modified("url\":\"https://www.mlb.com/players", "url\":\"https://mlb.com/\\nnext"));
  assert(parse(valid, std::strlen(valid) + 1));

  if (argc == 2) {
    std::ifstream input(argv[1]);
    const std::string actual{std::istreambuf_iterator<char>(input), {}};
    assert(parse(actual.c_str(), actual.size() + 1));
    assert(Text(summary).find("Aaron Judge") != Text::npos);
    assert(web_search::source_host(source) == "www.mlb.com");
  }
}
