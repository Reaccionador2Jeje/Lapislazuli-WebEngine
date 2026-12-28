#include "lapislazuli/dom_parser.hpp"
#include "lapislazuli/render/display_list.hpp"
#include <algorithm>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>

using namespace lapislazuli;

// Line protocol: numeric fields followed by hex-encoded UTF-8.
static void field(const std::string& text) {
    static constexpr char digits[] = "0123456789abcdef";
    std::cout << " x";
    for (unsigned char c : text) std::cout << digits[c >> 4] << digits[c & 15];
    std::cout << '\n';
}

static void links(const layout::LayoutBox& box) {
    if (box.element && box.element->name() == "a") {
        if (auto href = box.element->getAttribute("href")) {
            std::cout << "link " << box.x << ' ' << box.y << ' '
                      << box.width << ' ' << box.height;
            field(*href);
        }
    }
    for (const auto& child : box.children) links(child);
}

int main(int argc, char** argv) try {
    if (argc != 3) return 2;
    const double width = std::clamp(std::stoi(argv[1]), 100, 8192);
    const double height = std::clamp(std::stoi(argv[2]), 100, 8192);
    std::string source(std::istreambuf_iterator<char>(std::cin), {});
    auto doc = html::DocumentParser{}.parse(source);
    if (!doc || !doc->documentElement()) return 1;
    const auto titles = doc->getElementsByTagName("title");
    std::cout << "title";
    field(titles.empty() ? "" : titles.front()->textContent());

    std::string cssText = R"(
        body { padding:16px; color:#202833; font-size:16px }
        head,script,style,title,meta,link { display:none }
        p,h1,h2,h3,li,section,header,main,nav { display:block; margin-bottom:12px }
        h1 {font-size:28px; font-weight:bold}
        h2 {font-size:22px; font-weight:bold}
        a {color:#124eaa}
    )";
    for (auto* style : doc->getElementsByTagName("style"))
        cssText += "\n" + style->textContent();
    auto sheet = css::Parser{}.parse(cssText);
    auto styles = css::StyleResolver{}.computeTree(*doc, {&sheet});
    auto layout = layout::LayoutEngine{}.layout(*doc, styles, {width, height, 16});
    auto list = render::DisplayListBuilder{}.build(layout, styles);
    std::cout << "size " << list.documentWidth << ' ' << list.documentHeight << '\n';
    for (const auto& cmd : list.commands) {
        using Type = render::CommandType;
        const char* kind = cmd.type == Type::DrawText ? "text" :
            cmd.type == Type::FillRect ? "fill" : cmd.type == Type::StrokeRect ? "border" : "image";
        const auto& r = cmd.bounds;
        const auto& c = cmd.color;
        std::cout << kind << ' ' << r.x << ' ' << r.y << ' ' << r.width << ' ' << r.height
                  << ' ' << (c.red * 65536 + c.green * 256 + c.blue)
                  << ' ' << cmd.strokeWidth << ' ' << cmd.fontSize << ' ' << cmd.bold << ' ' << cmd.italic;
        field(cmd.text);
    }
    links(layout.root);
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
