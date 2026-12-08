#include "catalog/catalog_fast_json.hpp"
#include "catalog/catalog_parse_policy.hpp"

#include <cassert>
#include <memory>
#include <string>
#include <vector>

using namespace psvitaalive::catalog_parse;
int main() {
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
}
