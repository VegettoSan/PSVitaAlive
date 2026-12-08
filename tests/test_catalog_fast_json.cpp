#include "catalog/catalog_fast_json.hpp"
#include "catalog/catalog_fast_budget.hpp"
#include "catalog/catalog_parse_policy.hpp"

#include <cassert>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

using namespace psvitaalive::catalog_parse;
int main(int argc, char** argv) {
    std::string raw = R"([{"name":"","n":"compact","tid":"TEST00001","d":"niño ☀",
        "ss":["","uno",null,"dos","tres","cuatro","cinco"],
        "l":[{"t":"Plugin","rq":false},{"t":"Download","rec":true,"sz":6442450944}],
        "desc":null},{"n":"next"}])";
    const auto size = raw.size();
    raw.resize(size + YYJSON_PADDING_SIZE);
    auto doc = std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)>(
        yyjson_read_opts(raw.data(), size, YYJSON_READ_INSITU, nullptr, nullptr), &yyjson_doc_free);
    assert(doc && yyjson_is_arr(yyjson_doc_get_root(doc.get())));
    const auto root = FastJsonValue(yyjson_doc_get_root(doc.get()));
    const auto items = root.getArray();
    assert(items.size()==2);
    auto iter=items.begin();
    const auto item=*iter;
    assert(std::string(fastField(item,"name","n").string()).empty());
    assert(std::string(fastField(item,"title_id","tid").string())=="TEST00001");
    assert(std::string(fastField(item,"desc","d").string())=="niño ☀");
    const auto links=fastField(item,"links","l").getArray();
    auto link=links.begin();
    assert((*link)["rq"].isBool() && !(*link)["rq"].getBoolean());
    ++link;
    assert((*link)["rec"].getBoolean() && (*link)["sz"].getUInteger()==6442450944ULL);
    ++link;
    assert(!(link!=links.end()));
    std::vector<std::string> shots;
    appendStrings(fastField(item,"screenshots","ss"),shots,4);
    assert((shots==std::vector<std::string>{"uno","dos","tres","cuatro"}));
    ++iter;
    assert(std::string(fastField(*iter,"name","n").string())=="next");
    ++iter;
    assert(!(iter!=items.end()));
    assert(!yyjson_read("[{]",3,0));
    assert(!yyjson_read("[] trailing",11,0));
    // Use the bounded reader wired to the game catalogs. A tiny budget
    // fails without leaving a live allocation behind for the SDK fallback.
    const std::string game = R"([{
        "title_ids":{"US":"PCSE00001"},"name":"Legacy Vita","cover":"https://example.org/a.png",
        "links":[{"type":"Download","title_id":"PCSE00001","content_id":"BASE","zrif":"TEST-ZRIF","size":6442450944},
                 {"type":"DLC","title_id":"PCSE99999","contentId":"ADDON","license":"TEST-ADDON"}]},
        {"tids":{"EU":"PCSB00001"},"n":"Compact Vita","cv":"https://example.org/b.png",
        "l":[{"t":"Download","tid":"PCSB00001","coid":"BASE2","zr":"COMPACT","sz":6442450944}]}])";
    auto readGame = [&game](BoundedJsonAllocator& budget, std::string& bytes) {
        bytes = game;
        bytes.resize(game.size() + YYJSON_PADDING_SIZE);
        const auto allocator = budget.interface();
        return std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)>(
            yyjson_read_opts(bytes.data(), game.size(), YYJSON_READ_INSITU, &allocator, nullptr),
            &yyjson_doc_free);
    };
    std::string gameBytes;
    BoundedJsonAllocator tiny(32);
    assert(!readGame(tiny, gameBytes));
    assert(tiny.liveBytes() == 0);
    BoundedJsonAllocator sufficient(64 * 1024);
    auto gameDoc = readGame(sufficient, gameBytes);
    assert(gameDoc && sufficient.liveBytes() > 0 && sufficient.peakBytes() <= 64 * 1024);
    const auto gameRows = FastJsonValue(yyjson_doc_get_root(gameDoc.get())).getArray();
    assert(gameRows.size() == 2);
    auto rows = gameRows.begin();
    const auto legacy = *rows;
    assert(std::string(fastField(legacy, "title_ids", "tids")["US"].string()) == "PCSE00001");
    assert(std::string(fastField(legacy, "cover", "cv").string()) == "https://example.org/a.png");
    const auto legacyLinks = fastField(legacy, "links", "l").getArray();
    auto legacyLink = legacyLinks.begin();
    assert(std::string(fastField(*legacyLink, "content_id", "coid").string()) == "BASE");
    assert(std::string(fastField(*legacyLink, "zrif", "zr").string()) == "TEST-ZRIF");
    ++legacyLink;
    assert(std::string(fastField(*legacyLink, "type", "t").string()) == "DLC");
    assert(std::string(fastField(*legacyLink, "title_id", "tid").string()) == "PCSE99999");
    assert(std::string(fastField(*legacyLink, "contentId", "coi").string()) == "ADDON");
    ++rows;
    const auto compact = *rows;
    assert(std::string(fastField(compact, "title_ids", "tids")["EU"].string()) == "PCSB00001");
    assert(std::string(fastField(compact, "cover", "cv").string()) == "https://example.org/b.png");
    const auto compactLink = *fastField(compact, "links", "l").getArray().begin();
    assert(std::string(fastField(compactLink, "content_id", "coid").string()) == "BASE2");
    assert(std::string(fastField(compactLink, "zrif", "zr").string()) == "COMPACT");
    assert(fastField(compactLink, "size", "sz").getUInteger() == 6442450944ULL);
    assert(imageResourceHash("PV", "PCSB00001", "cover") != imageResourceHash("H", "PCSB00001", "cover"));
    assert(imageResourceHash("PSP", "PCSB00001", "cover") != imageResourceHash("PS1", "PCSB00001", "cover"));
    gameDoc.reset();
    assert(sufficient.liveBytes() == 0);

    // Optional in host runs: verify the current public game snapshots are
    // admitted by the same game DOM budget, without logging catalog content.
    for (int arg = 1; arg < argc; ++arg) {
        std::ifstream input(argv[arg], std::ios::binary);
        assert(input);
        std::string document{std::istreambuf_iterator<char>(input), {}};
        const auto documentSize = document.size();
        document.resize(documentSize + YYJSON_PADDING_SIZE);
        BoundedJsonAllocator actual(16 * 1024 * 1024);
        const auto allocator = actual.interface();
        std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)> result(
            yyjson_read_opts(document.data(), documentSize, YYJSON_READ_INSITU, &allocator, nullptr),
            &yyjson_doc_free);
        assert(result && yyjson_is_arr(yyjson_doc_get_root(result.get())));
        std::cout << argv[arg] << ": input=" << documentSize
                  << ", entries=" << yyjson_arr_size(yyjson_doc_get_root(result.get()))
                  << ", DOM peak upper bound=" << actual.peakBytes() << '\n';
        result.reset();
        assert(actual.liveBytes() == 0);
    }
}
