import json
import os
import shlex
import urllib.parse
import shutil
import subprocess
import tempfile
import textwrap
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]

DRIVER = r'''
#include <cstdio>
#include <cstring>
#include <expected>
#include <string>
#include <vector>

#include "cJSON.h"
#include "web_search_format.h"

struct StubError {
    std::string message;
    std::string ToString() const { return message; }
};

template <typename T>
using StubResult = std::expected<T, StubError>;

struct StubHttp {
    std::vector<std::string> chunks;
    bool fail = false;
    size_t index = 0;

    StubResult<int> Read(char* buffer, size_t buffer_size) {
        if (fail) {
            return std::unexpected(StubError{"read failed"});
        }
        if (index >= chunks.size()) {
            return 0;
        }
        const std::string& chunk = chunks[index++];
        size_t n = chunk.size() < buffer_size ? chunk.size() : buffer_size;
        std::memcpy(buffer, chunk.data(), n);
        return static_cast<int>(n);
    }
};

static std::string Repeat(const std::string& unit, int times) {
    std::string out;
    for (int i = 0; i < times; i++) {
        out += unit;
    }
    return out;
}

int main() {
    cJSON* out = cJSON_CreateObject();

    // TruncateUtf8: ASCII unchanged, CJK boundary, emoji, zero.
    cJSON_AddStringToObject(out, "truncate_ascii", TruncateUtf8("hello", 10).c_str());
    std::string cjk = "a" + Repeat("\xe4\xb8\xad", 100);  // 301 bytes
    std::string cjk_cut = TruncateUtf8(cjk, 300);
    cJSON_AddStringToObject(out, "truncate_cjk", cjk_cut.c_str());
    cJSON_AddNumberToObject(out, "truncate_cjk_len", (double)cjk_cut.size());
    cJSON_AddStringToObject(out, "truncate_emoji",
                            TruncateUtf8("\xf0\x9f\x99\x82", 3).c_str());  // "🙂" cut mid-char
    cJSON_AddStringToObject(out, "truncate_zero", TruncateUtf8("abc", 0).c_str());

    // ReadBounded: chunks, overflow, empty, exact cap, read error.
    StubHttp chunks;
    chunks.chunks = {"abc", "def"};
    auto read_chunks = ReadBounded(chunks, 100);
    cJSON_AddStringToObject(out, "read_chunks", read_chunks ? read_chunks->c_str() : "<err>");

    StubHttp overflow;
    overflow.chunks = {"1234567890", "1234567890"};
    auto read_overflow = ReadBounded(overflow, 15);
    cJSON_AddBoolToObject(out, "read_overflow_is_error", !read_overflow);
    cJSON_AddStringToObject(out, "read_overflow_msg",
                            read_overflow ? "" : read_overflow.error().c_str());

    StubHttp empty;
    auto read_empty = ReadBounded(empty, 15);
    cJSON_AddStringToObject(out, "read_empty", read_empty ? read_empty->c_str() : "<err>");

    StubHttp exact;
    exact.chunks = {"1234567890", "1234567890"};
    auto read_exact = ReadBounded(exact, 20);
    cJSON_AddStringToObject(out, "read_exact", read_exact ? read_exact->c_str() : "<err>");

    StubHttp broken;
    broken.chunks = {"abc"};
    broken.fail = true;
    auto read_broken = ReadBounded(broken, 20);
    cJSON_AddBoolToObject(out, "read_error_is_error", !read_broken);

    // FormatWebSearchResults: parse error and empty results.
    auto format_error = FormatWebSearchResults("not json {", "nothing");
    cJSON_AddBoolToObject(out, "format_parse_is_error", !format_error);

    auto format_empty = FormatWebSearchResults("{\"results\":[]}", "nothing");
    cJSON_AddStringToObject(out, "format_empty",
                            format_empty ? format_empty->c_str() : "<err>");

    // Mixed-language response: the snippet crosses the 300-byte limit inside
    // the last Chinese character (one ASCII letter + 100 x 3-byte chars).
    std::string mixed =
        std::string("{\"answer\":\"Fresh data \xf0\x9f\x99\x82 here\",") +
        "\"results\":[{\"title\":\"Тест title\",\"url\":\"https://example.com/x\","
        "\"content\":\"a" + Repeat("\xe4\xb8\xad", 100) + "\"}]}";
    auto format_mixed = FormatWebSearchResults(mixed, "mixed");
    cJSON_AddBoolToObject(out, "format_mixed_ok", (bool)format_mixed);
    if (format_mixed) {
        cJSON_AddStringToObject(out, "format_mixed_text", format_mixed->c_str());
        // Serialize as an MCP reply text content block and print it so the
        // test can verify the serialized reply still decodes.
        cJSON* reply = cJSON_CreateObject();
        cJSON_AddStringToObject(reply, "jsonrpc", "2.0");
        cJSON_AddNumberToObject(reply, "id", 7);
        cJSON* result = cJSON_CreateObject();
        cJSON* content = cJSON_CreateArray();
        cJSON* block = cJSON_CreateObject();
        cJSON_AddStringToObject(block, "type", "text");
        cJSON_AddStringToObject(block, "text", format_mixed->c_str());
        cJSON_AddItemToArray(content, block);
        cJSON_AddItemToObject(result, "content", content);
        cJSON_AddItemToObject(reply, "result", result);
        char* serialized = cJSON_PrintUnformatted(reply);
        cJSON_AddStringToObject(out, "format_mixed_reply", serialized);
        free(serialized);
        cJSON_Delete(reply);
    }

    // Result-level truncation must stay on a UTF-8 boundary.
    std::string big = "{\"results\":[";
    for (int i = 0; i < 30; i++) {
        if (i > 0) big += ",";
        big += "{\"title\":\"t" + std::to_string(i) + "\",\"content\":\"" +
               Repeat("\xe4\xb8\xad", 100) + "\"}";
    }
    big += "]}";
    auto format_big = FormatWebSearchResults(big, "big");
    cJSON_AddBoolToObject(out, "format_truncated_ok", (bool)format_big);
    if (format_big) {
        cJSON_AddNumberToObject(out, "format_truncated_len", (double)format_big->size());
        const std::string suffix = "\n... (truncated)";
        cJSON_AddBoolToObject(out, "format_truncated_suffix",
                              format_big->size() > suffix.size() &&
                                  format_big->compare(format_big->size() - suffix.size(),
                                                      suffix.size(), suffix) == 0);
        cJSON_AddStringToObject(out, "format_truncated_text", format_big->c_str());
    }

    // ReadJsonClipped: long values are cut across chunks on character and
    // escape boundaries; short values, keys and structure pass through.
    StubHttp clip;
    clip.chunks = {"{\"url\":\"https://a.example/\",\"d\":\"ab", "cdef\\\"gh\\\"ij\"",
                   ",\"z\":\"\xe4\xb8\xad\xe4\xb8", "\xad\xe4\xb8\xad\",\"e\":\"x\\u00e9y\",\"n\":[1,2]}"};
    auto read_clip = ReadJsonClipped(clip, 200, 7);
    cJSON_AddStringToObject(out, "clip_body", read_clip ? read_clip->c_str() : "<err>");

    StubHttp clip_short;
    clip_short.chunks = {"{\"a\":\"short\",\"b\":\"\\\"q\\\"\"}"};
    auto read_clip_short = ReadJsonClipped(clip_short, 200, 64);
    cJSON_AddStringToObject(out, "clip_short", read_clip_short ? read_clip_short->c_str() : "<err>");

    StubHttp clip_big;
    clip_big.chunks = {"{\"d\":\"" + Repeat("x", 1000), Repeat("y", 1000), Repeat("z", 1000) + "\"}"};
    auto read_clip_big = ReadJsonClipped(clip_big, 100, 50);
    cJSON_AddNumberToObject(out, "clip_big_len", read_clip_big ? (double)read_clip_big->size() : -1);

    StubHttp clip_overflow;
    clip_overflow.chunks = {"[" + Repeat("1,", 100) + "1]"};
    auto read_clip_overflow = ReadJsonClipped(clip_overflow, 50, 50);
    cJSON_AddBoolToObject(out, "clip_overflow_is_error", !read_clip_overflow);

    // ReadJsonClipped: a surrogate pair escape is kept or dropped as one unit,
    // also when a read ends between or inside its two escapes. 2042 bytes plus
    // the 12-byte pair passes the 2048-byte limit; 2036 plus the pair fits.
    std::string pair_head = "{\"d\":\"" + Repeat("a", 1018);
    StubHttp pair_drop;
    pair_drop.chunks = {pair_head, Repeat("a", 1024), "\\uD83D", "\\uDE00\"}"};
    auto read_pair_drop =
        ReadJsonClipped(pair_drop, kMaxWebSearchResponseBytes, kMaxWebSearchStringBytes);
    cJSON_AddStringToObject(out, "pair_drop", read_pair_drop ? read_pair_drop->c_str() : "<err>");
    cJSON* pair_drop_json = read_pair_drop ? cJSON_Parse(read_pair_drop->c_str()) : nullptr;
    cJSON_AddBoolToObject(out, "pair_drop_parses", pair_drop_json != nullptr);
    cJSON_Delete(pair_drop_json);

    StubHttp pair_keep;
    pair_keep.chunks = {pair_head, Repeat("a", 1018) + "\\uD8", "3D\\uDE", "00\"}"};
    auto read_pair_keep =
        ReadJsonClipped(pair_keep, kMaxWebSearchResponseBytes, kMaxWebSearchStringBytes);
    cJSON_AddStringToObject(out, "pair_keep", read_pair_keep ? read_pair_keep->c_str() : "<err>");

    // Lone surrogate escapes are dropped, one byte per read.
    StubHttp lone;
    std::string lone_json =
        "{\"d\":\"x\\uD83Dy\",\"e\":\"\\uD83D\",\"f\":\"\\uDE00z\","
        "\"g\":\"\\uD83D\\u0041\\uD83D\\n\\uD83D\\uD83D\\uDE00\"}";
    for (char ch : lone_json) {
        lone.chunks.push_back(std::string(1, ch));
    }
    auto read_lone = ReadJsonClipped(lone, 200, 64);
    cJSON_AddStringToObject(out, "lone", read_lone ? read_lone->c_str() : "<err>");
    cJSON* lone_json_parsed = read_lone ? cJSON_Parse(read_lone->c_str()) : nullptr;
    cJSON_AddBoolToObject(out, "lone_parses", lone_json_parsed != nullptr);
    cJSON_Delete(lone_json_parsed);

    // The string limit never cuts inside an escape, and a body that ends
    // inside an escape keeps none of it.
    StubHttp escape_limit;
    escape_limit.chunks = {
        "{\"a\":\"abcdef\\u00e9\",\"b\":\"\\uD83D\\uDE00\",\"c\":\"x\\u00e9\"}"};
    auto read_escape_limit = ReadJsonClipped(escape_limit, 200, 11);
    cJSON_AddStringToObject(out, "escape_limit",
                            read_escape_limit ? read_escape_limit->c_str() : "<err>");

    StubHttp escape_end;
    escape_end.chunks = {"{\"d\":\"ab\\uD8"};
    auto read_escape_end = ReadJsonClipped(escape_end, 200, 64);
    cJSON_AddStringToObject(out, "escape_end", read_escape_end ? read_escape_end->c_str() : "<err>");

    // FormatFirecrawlSearchResults: parse error, missing data, web results.
    auto firecrawl_error = FormatFirecrawlSearchResults("not json {", "nothing");
    cJSON_AddBoolToObject(out, "firecrawl_parse_is_error", !firecrawl_error);
    cJSON_AddStringToObject(out, "firecrawl_parse_msg",
                            firecrawl_error ? "" : firecrawl_error.error().c_str());

    auto firecrawl_empty = FormatFirecrawlSearchResults("{\"success\":true}", "nothing");
    cJSON_AddStringToObject(out, "firecrawl_empty",
                            firecrawl_empty ? firecrawl_empty->c_str() : "<err>");

    std::string firecrawl =
        "{\"success\":true,\"data\":{\"web\":[{\"title\":\"First\",\"url\":\"https://a.example/\","
        "\"description\":\"a" + Repeat("\xe4\xb8\xad", 100) + "\"},"
        "{\"title\":\"Second\",\"url\":\"https://b.example/\",\"description\":\"short\"}]}}";
    auto firecrawl_web = FormatFirecrawlSearchResults(firecrawl, "web");
    cJSON_AddStringToObject(out, "firecrawl_web", firecrawl_web ? firecrawl_web->c_str() : "<err>");

    // UrlEncodeComponent: unreserved characters pass, everything else (space,
    // reserved punctuation, UTF-8 bytes) is percent-encoded with upper-case hex.
    cJSON_AddStringToObject(out, "encode_unreserved",
                            UrlEncodeComponent("AZaz09-._~").c_str());
    cJSON_AddStringToObject(out, "encode_space", UrlEncodeComponent("sample query").c_str());
    cJSON_AddStringToObject(out, "encode_mixed",
                            UrlEncodeComponent("C++ & \"rust\" #esp32 \xe5\x8c\x97\xe4\xba\xac 100%/?=").c_str());
    cJSON_AddStringToObject(out, "encode_empty", UrlEncodeComponent("").c_str());

    // FormatSearchApiSearchResults: parse error, the no-results answer (HTTP 200
    // with an error message and no organic_results), another error message,
    // and organic results read from "link" and "snippet".
    auto searchapi_error = FormatSearchApiSearchResults("not json {", "nothing");
    cJSON_AddBoolToObject(out, "searchapi_parse_is_error", !searchapi_error);
    cJSON_AddStringToObject(out, "searchapi_parse_msg",
                            searchapi_error ? "" : searchapi_error.error().c_str());

    auto searchapi_none = FormatSearchApiSearchResults(
        "{\"search_metadata\":{\"status\":\"Success\"},"
        "\"error\":\"Google didn't return any results.\"}", "nothing");
    cJSON_AddStringToObject(out, "searchapi_none",
                            searchapi_none ? searchapi_none->c_str() : "<err>");

    auto searchapi_failed = FormatSearchApiSearchResults(
        "{\"error\":\"Unsupported `num` parameter value.\"}", "nothing");
    cJSON_AddBoolToObject(out, "searchapi_failed_is_error", !searchapi_failed);
    cJSON_AddStringToObject(out, "searchapi_failed_msg",
                            searchapi_failed ? "" : searchapi_failed.error().c_str());

    auto searchapi_empty = FormatSearchApiSearchResults("{\"organic_results\":[]}", "nothing");
    cJSON_AddStringToObject(out, "searchapi_empty",
                            searchapi_empty ? searchapi_empty->c_str() : "<err>");

    std::string searchapi =
        "{\"search_metadata\":{\"status\":\"Success\"},\"organic_results\":["
        "{\"position\":1,\"title\":\"First\",\"link\":\"https://a.example/\","
        "\"displayed_link\":\"a.example\",\"snippet\":\"a" + Repeat("\xe4\xb8\xad", 100) + "\"},"
        "{\"position\":2,\"title\":\"Second\",\"link\":\"https://b.example/\","
        "\"snippet\":\"short\"},"
        "{\"position\":3,\"title\":\"Third\",\"link\":\"https://c.example/\"}],"
        "\"pagination\":{\"current\":1}}";
    auto searchapi_web = FormatSearchApiSearchResults(searchapi, "web");
    cJSON_AddStringToObject(out, "searchapi_web", searchapi_web ? searchapi_web->c_str() : "<err>");

    char* printed = cJSON_PrintUnformatted(out);
    puts(printed);
    free(printed);
    cJSON_Delete(out);
    return 0;
}
'''

PROBE = r'''
#include <expected>
#include <string>
#include "cJSON.h"
#include "web_search_format.h"
int main() { return 0; }
'''


class WebSearchFormatTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        compiler = shlex.split(os.environ.get("CXX", "c++"))
        if not compiler or shutil.which(compiler[0]) is None:
            raise unittest.SkipTest("requires a host C++23 compiler")
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            cjson_flags = shlex.split(os.environ.get("MCP_CJSON_CFLAGS", "-I/usr/include/cjson"))
            libs = shlex.split(os.environ.get("MCP_CJSON_LIBS", "-lcjson"))
            (tmp_path / "probe.cc").write_text(textwrap.dedent(PROBE))
            probe = subprocess.run(
                compiler + ["-std=c++23", *cjson_flags, "-I", str(REPO_ROOT / "main"),
                            str(tmp_path / "probe.cc"), *libs, "-o", str(tmp_path / "probe")],
                capture_output=True, text=True)
            if probe.returncode != 0:
                raise unittest.SkipTest(
                    "requires C++23 and cJSON development headers: " + probe.stderr)
            (tmp_path / "driver.cc").write_text(textwrap.dedent(DRIVER))
            build = subprocess.run(
                compiler + ["-std=c++23", *cjson_flags, "-I", str(REPO_ROOT / "main"),
                            str(tmp_path / "driver.cc"), *libs, "-o", str(tmp_path / "driver")],
                capture_output=True, text=True)
            if build.returncode != 0:
                raise AssertionError("driver failed to build: " + build.stderr)
            run = subprocess.run([str(tmp_path / "driver")], capture_output=True, text=True)
            if run.returncode != 0:
                raise AssertionError("driver failed to run: " + run.stderr)
            cls.results = json.loads(run.stdout)

    def test_truncate_utf8(self):
        r = self.results
        self.assertEqual(r["truncate_ascii"], "hello")
        # 1 ASCII + 100 x 3-byte CJK = 301 bytes; a 300-byte cut lands inside
        # the last character and must drop it entirely (1 + 99*3 = 298 bytes).
        self.assertEqual(r["truncate_cjk_len"], 298)
        self.assertEqual(r["truncate_cjk"], "a" + "中" * 99)
        r["truncate_cjk"].encode("utf-8").decode("utf-8")  # must decode strictly
        self.assertEqual(r["truncate_emoji"], "")
        self.assertEqual(r["truncate_zero"], "")

    def test_read_bounded(self):
        r = self.results
        self.assertEqual(r["read_chunks"], "abcdef")
        self.assertTrue(r["read_overflow_is_error"])
        self.assertIn("exceeds", r["read_overflow_msg"])
        self.assertEqual(r["read_empty"], "")
        self.assertEqual(r["read_exact"], "1234567890" * 2)
        self.assertTrue(r["read_error_is_error"])

    def test_format_parse_and_empty(self):
        r = self.results
        self.assertTrue(r["format_parse_is_error"])
        self.assertEqual(r["format_empty"], "No results found for: nothing")

    def test_serialized_reply_decodes(self):
        r = self.results
        self.assertTrue(r["format_mixed_ok"])
        reply = r["format_mixed_reply"]
        # The serialized reply must decode strictly as UTF-8 and as JSON.
        decoded = reply.encode("utf-8").decode("utf-8", "strict")
        parsed = json.loads(decoded)
        text = parsed["result"]["content"][0]["text"]
        self.assertEqual(text, r["format_mixed_text"])
        self.assertNotIn("\ufffd", text)
        self.assertIn("Fresh data 🙂 here", text)
        self.assertIn("Тест title", text)
        # Snippet was cut at 300 bytes: one ASCII letter + 99 CJK chars + "...".
        self.assertIn("a" + "中" * 99 + "...", text)
        self.assertNotIn("中" * 100, text)

    def test_result_truncation_boundary(self):
        r = self.results
        self.assertTrue(r["format_truncated_ok"])
        self.assertTrue(r["format_truncated_suffix"])
        self.assertLessEqual(r["format_truncated_len"], 5000 + len("\n... (truncated)"))
        text = r["format_truncated_text"]
        text.encode("utf-8").decode("utf-8", "strict")
        self.assertNotIn("\ufffd", text)

    def test_read_json_clipped(self):
        r = self.results
        self.assertEqual(json.loads(r["clip_body"]), {
            "url": "https:/", "d": "abcdef", "z": "中中", "e": "x\u00e9", "n": [1, 2]})
        self.assertEqual(json.loads(r["clip_short"]), {"a": "short", "b": '"q"'})
        self.assertEqual(r["clip_big_len"], len('{"d":""}') + 50)
        self.assertTrue(r["clip_overflow_is_error"])

    def test_read_json_clipped_surrogate_pairs(self):
        r = self.results
        self.assertTrue(r["pair_drop_parses"])
        self.assertEqual(json.loads(r["pair_drop"]), {"d": "a" * 2042})
        self.assertEqual(json.loads(r["pair_keep"]), {"d": "a" * 2036 + "\U0001F600"})
        self.assertTrue(r["lone_parses"])
        self.assertEqual(json.loads(r["lone"]), {"d": "xy", "e": "", "f": "z", "g": "A\n\U0001F600"})
        self.assertEqual(json.loads(r["escape_limit"]), {"a": "abcdef", "b": "", "c": "x\u00e9"})
        self.assertEqual(r["escape_end"], '{"d":"ab')

    def test_firecrawl_results(self):
        r = self.results
        self.assertTrue(r["firecrawl_parse_is_error"])
        self.assertEqual(r["firecrawl_parse_msg"], "Failed to parse Firecrawl response")
        self.assertEqual(r["firecrawl_empty"], "No results found for: nothing")
        text = r["firecrawl_web"]
        self.assertNotIn("Answer:", text)
        self.assertTrue(text.startswith("1. First\n   URL: https://a.example/\n   a" + "中" * 99 + "...\n"))
        self.assertTrue(text.endswith("\n---\n2. Second\n   URL: https://b.example/\n   short\n"))

    def test_url_encode_component(self):
        r = self.results
        self.assertEqual(r["encode_unreserved"], "AZaz09-._~")
        self.assertEqual(r["encode_space"], "sample%20query")
        mixed = 'C++ & "rust" #esp32 北京 100%/?='
        self.assertEqual(r["encode_mixed"], urllib.parse.quote(mixed, safe=""))
        self.assertEqual(urllib.parse.unquote(r["encode_mixed"]), mixed)
        self.assertEqual(r["encode_empty"], "")

    def test_searchapi_results(self):
        r = self.results
        self.assertTrue(r["searchapi_parse_is_error"])
        self.assertEqual(r["searchapi_parse_msg"], "Failed to parse SearchApi response")
        self.assertEqual(r["searchapi_none"], "No results found for: nothing")
        self.assertTrue(r["searchapi_failed_is_error"])
        self.assertEqual(r["searchapi_failed_msg"],
                         "SearchApi error: Unsupported `num` parameter value.")
        self.assertEqual(r["searchapi_empty"], "No results found for: nothing")
        text = r["searchapi_web"]
        self.assertNotIn("Answer:", text)
        self.assertTrue(text.startswith("1. First\n   URL: https://a.example/\n   a" + "中" * 99 + "...\n"))
        self.assertIn("\n---\n2. Second\n   URL: https://b.example/\n   short\n", text)
        self.assertTrue(text.endswith("\n---\n3. Third\n   URL: https://c.example/\n"))


if __name__ == "__main__":
    unittest.main()
