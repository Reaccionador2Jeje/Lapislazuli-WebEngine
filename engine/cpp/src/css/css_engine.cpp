#include <unordered_set>
#include "lapislazuli/css/css_engine.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <iterator>
#include <sstream>
#include <tuple>
namespace lapislazuli::css {
namespace {
bool ws(char c){return std::isspace(static_cast<unsigned char>(c))!=0;}
bool startName(char c){auto u=static_cast<unsigned char>(c);return std::isalpha(u)!=0||c=='_'||u>=128;}
bool nameChar(char c){auto u=static_cast<unsigned char>(c);return std::isalnum(u)!=0||c=='_'||c=='-'||u>=128;}
std::string lower(std::string s){std::transform(s.begin(),s.end(),s.begin(),[](unsigned char c){return char(std::tolower(c));});return s;}
std::string trim(std::string s){auto a=std::find_if_not(s.begin(),s.end(),ws);auto b=std::find_if_not(s.rbegin(),s.rend(),ws).base();return a>=b?std::string{}:std::string(a,b);}
std::vector<std::string> words(const std::string&s){std::istringstream in(s);std::vector<std::string>v;std::string x;while(in>>x)v.push_back(x);return v;}
std::optional<Length> parseLength(std::string_view raw){auto s=trim(std::string(raw));if(s=="auto")return Length{0,LengthUnit::Auto};if(s.empty())return std::nullopt;char*end=nullptr;double n=std::strtod(s.c_str(),&end);if(end==s.c_str()||!std::isfinite(n))return std::nullopt;auto u=lower(trim(std::string(end)));if(u.empty())return Length{n,LengthUnit::Number};if(u=="px")return Length{n,LengthUnit::Px};if(u=="%")return Length{n,LengthUnit::Percent};if(u=="em")return Length{n,LengthUnit::Em};if(u=="rem")return Length{n,LengthUnit::Rem};return std::nullopt;}
bool hasClass(const dom::Element&e,std::string_view wanted){auto*v=e.getAttribute("class");if(!v)return false;std::size_t p=0;while(p<v->size()){while(p<v->size()&&ws((*v)[p]))++p;auto b=p;while(p<v->size()&&!ws((*v)[p]))++p;if(p>b&&std::string_view(*v).substr(b,p-b)==wanted)return true;}return false;}
bool simpleMatch(const SimpleSelector&s,const dom::Element&e){
 if(!s.tag.empty()&&s.tag!="*"&&s.tag!=e.name())return false;
 if(!s.id.empty()){auto*v=e.getAttribute("id");if(!v||*v!=s.id)return false;}
 for(const auto&c:s.classes)if(!hasClass(e,c))return false;
 for (const auto& a : s.attributes) {
     const auto* value = e.getAttribute(a.name);
     if (!value) return false;
     const auto& key = a.value;
     if (key.empty() && (a.match == AttributeMatch::Prefix ||
         a.match == AttributeMatch::Suffix || a.match == AttributeMatch::Substring)) return false;
     switch (a.match) {
         case AttributeMatch::Exists: break;
         case AttributeMatch::Exact: if (*value != key) return false; break;
         case AttributeMatch::Prefix: if (!value->starts_with(key)) return false; break;
         case AttributeMatch::Suffix: if (!value->ends_with(key)) return false; break;
         case AttributeMatch::Substring: if (value->find(key) == std::string::npos) return false; break;
         case AttributeMatch::Dash: if (*value != key && !value->starts_with(key + "-")) return false; break;
         case AttributeMatch::Word: {
             const auto tokens = words(*value);
             if (std::find(tokens.begin(), tokens.end(), key) == tokens.end()) return false;
             break;
         }
     }
 }
 if (!s.pseudo_classes.empty()) {
     bool first = true, last = true, seen = false;
     if (auto* parent = e.parent()) {
         for (const auto& node : parent->children()) {
             if (node.get() == &e) seen = true;
             else if (node->type() == dom::NodeType::Element) {
                 if (seen) { last = false; break; }
                 first = false;
             }
         }
     }
     for (const auto& name : s.pseudo_classes) {
         if (name == "first-child" && !first) return false;
         if (name == "last-child" && !last) return false;
         if (name == "only-child" && !(first && last)) return false;
         if (name == "root" && (!e.parent() || e.parent()->type() != dom::NodeType::Document)) return false;
     }
 }
 return true;
}

// Walk right to left. Deduplicate candidates so repeated sibling and
// descendant combinators cannot recursively revisit the same subproblem.
bool matchSelector(const Selector& selector, const dom::Element& element) {
    if (selector.parts.empty() || selector.combinators.size() != selector.parts.size()-1) return false;
    using Elements = std::unordered_set<const dom::Element*>;
    Elements current{&element};
    for (auto i = selector.parts.size(); i-- > 0;) {
        Elements next;
        for (auto* candidate : current) {
            if (!simpleMatch(selector.parts[i], *candidate)) continue;
            if (!i) return true;
            auto* parent = candidate->parent();
            if (!parent) continue;
            const auto op = selector.combinators[i-1];
            if (op == Combinator::Adjacent || op == Combinator::GeneralSibling) {
                const dom::Element* previous = nullptr;
                for (const auto& node : parent->children()) {
                    if (node.get() == candidate) break;
                    if (node->type() != dom::NodeType::Element) continue;
                    previous = static_cast<const dom::Element*>(node.get());
                    if (op == Combinator::GeneralSibling) next.insert(previous);
                }
                if (op == Combinator::Adjacent && previous) next.insert(previous);
            } else {
                while (parent && parent->type() == dom::NodeType::Element) {
                    if (!next.insert(static_cast<const dom::Element*>(parent)).second ||
                        op == Combinator::Child) break;
                    parent = parent->parent();
                }
            }
        }
        if (next.empty()) return false;
        current.swap(next);
    }
    return false;
}
void expandFour(const std::string&prop,const std::string&value,std::vector<Declaration>&out,bool important){auto v=words(value);if(v.empty()||v.size()>4)return;auto t=v[0],r=v.size()>1?v[1]:t,b=v.size()>2?v[2]:t,l=v.size()>3?v[3]:r;out.push_back({prop+"-top",t,important});out.push_back({prop+"-right",r,important});out.push_back({prop+"-bottom",b,important});out.push_back({prop+"-left",l,important});}
std::vector<Declaration> parseDeclarations(const std::vector<Token>&t,std::size_t p,std::size_t end){std::vector<Declaration>out;while(p<end){while(p<end&&(t[p].type==TokenType::Whitespace||t[p].type==TokenType::Semicolon))++p;if(p>=end)break;if(t[p].type!=TokenType::Ident){while(p<end&&t[p].type!=TokenType::Semicolon)++p;continue;}auto prop=lower(t[p++].text);while(p<end&&t[p].type==TokenType::Whitespace)++p;if(p>=end||t[p].type!=TokenType::Colon){while(p<end&&t[p].type!=TokenType::Semicolon)++p;continue;}++p;std::string value;int depth=0;while(p<end){auto k=t[p].type;if(k==TokenType::OpenBrace)++depth;if(k==TokenType::CloseBrace&&depth)--depth;if(k==TokenType::Semicolon&&!depth)break;value+=t[p++].text;}if(p<end&&t[p].type==TokenType::Semicolon)++p;value=trim(value);bool important=false;auto bang=value.rfind('!');if(bang!=std::string::npos&&lower(trim(value.substr(bang+1)))=="important"){important=true;value=trim(value.substr(0,bang));}if(value.empty())continue;if(prop=="margin"||prop=="padding"||prop=="border-width")expandFour(prop=="border-width"?"border":prop,value,out,important);else if(prop=="border"){for(auto&w:words(value))if(parseLength(w)){expandFour("border",w,out,important);break;}out.push_back({prop,value,important});}else out.push_back({prop,value,important});}return out;}
bool compound(const std::vector<Token>&t,std::size_t&p,std::size_t end,SimpleSelector&s){bool used=false;if(p<end&&t[p].type==TokenType::Ident){s.tag=lower(t[p++].text);used=true;}else if(p<end&&t[p].type==TokenType::Delim&&t[p].text=="*"){s.tag="*";++p;used=true;}while(p<end){if(t[p].type==TokenType::Hash){s.id=t[p++].text.substr(1);used=true;}else if(t[p].type==TokenType::Dot){++p;if(p>=end||t[p].type!=TokenType::Ident)return false;s.classes.push_back(t[p++].text);used=true;}
else if (t[p].type == TokenType::Colon) {
    if (++p >= end || t[p].type != TokenType::Ident) return false;
    auto name = lower(t[p++].text);
    if (name != "first-child" && name != "last-child" &&
        name != "only-child" && name != "root") return false;
    s.pseudo_classes.push_back(std::move(name));
    used = true;
}
else if(t[p].type==TokenType::SquareOpen){
 ++p;while(p<end&&t[p].type==TokenType::Whitespace)++p;
 if(p>=end||t[p].type!=TokenType::Ident)return false;
 AttributeSelector a;a.name=lower(t[p++].text);
 while(p<end&&t[p].type==TokenType::Whitespace)++p;
 if (p < end && t[p].type == TokenType::Delim) {
     const auto& op = t[p++].text;
     if (op == "^") a.match = AttributeMatch::Prefix;
     else if (op == "$") a.match = AttributeMatch::Suffix;
     else if (op == "*") a.match = AttributeMatch::Substring;
     else if (op == "~") a.match = AttributeMatch::Word;
     else if (op == "|") a.match = AttributeMatch::Dash;
     else return false;
     if (p >= end || t[p].type != TokenType::Equals) return false;
 } else if (p < end && t[p].type == TokenType::Equals) a.match = AttributeMatch::Exact;
 if(p<end&&t[p].type==TokenType::Equals){
  ++p;while(p<end&&t[p].type==TokenType::Whitespace)++p;
  if(p>=end||(t[p].type!=TokenType::Ident&&t[p].type!=TokenType::String&&t[p].type!=TokenType::Hash))return false;
  a.value=t[p++].text;
  if(a.value.size()>=2&&((a.value.front()=='"'&&a.value.back()=='"')||(a.value.front()==static_cast<char>(39)&&a.value.back()==static_cast<char>(39))))a.value=a.value.substr(1,a.value.size()-2);
  else if(!a.value.empty()&&a.value.front()=='#')a.value.erase(a.value.begin());
 }else if(p<end&&t[p].type!=TokenType::SquareClose)return false;
 while(p<end&&t[p].type==TokenType::Whitespace)++p;
 if(p>=end||t[p].type!=TokenType::SquareClose)return false;
 ++p;s.attributes.push_back(std::move(a));used=true;
}else break;}return used;}
std::vector<Selector> selectorList(const std::vector<Token>&t,std::size_t p,std::size_t end){std::vector<Selector>out;while(p<end){while(p<end&&t[p].type==TokenType::Whitespace)++p;Selector s;SimpleSelector first;if(!compound(t,p,end,first)){while(p<end&&t[p].type!=TokenType::Comma)++p;if(p<end)++p;continue;}s.parts.push_back(std::move(first));bool valid=true;while(p<end){bool space=false;while(p<end&&t[p].type==TokenType::Whitespace){space=true;++p;}if(p>=end||t[p].type==TokenType::Comma)break;Combinator c=Combinator::Descendant;if(t[p].type==TokenType::Greater || t[p].text=="+" || t[p].text=="~"){
 c = t[p].text=="+" ? Combinator::Adjacent :
     t[p].text=="~" ? Combinator::GeneralSibling : Combinator::Child;++p;while(p<end&&t[p].type==TokenType::Whitespace)++p;}else if(!space){valid=false;break;}SimpleSelector next;if(!compound(t,p,end,next)){valid=false;break;}s.combinators.push_back(c);s.parts.push_back(std::move(next));}if(valid)out.push_back(std::move(s));while(p<end&&t[p].type!=TokenType::Comma)++p;if(p<end)++p;}return out;}
struct Winner{std::string value;bool important=false;unsigned specificity=0;std::size_t order=0;bool set=false;};
void apply(std::unordered_map<std::string,Winner>&w,const Declaration&d,unsigned spec,std::size_t order){auto&c=w[d.property];auto a=std::tuple{d.important,spec,order},b=std::tuple{c.important,c.specificity,c.order};if(!c.set||a>=b)c={d.value,d.important,spec,order,true};}
bool inherited(std::string_view p){static constexpr std::string_view names[]={"color","cursor","direction","font-family","font-size","font-style","font-weight","letter-spacing","line-height","text-align","text-indent","text-transform","visibility","white-space","word-spacing"};return std::find(std::begin(names),std::end(names),p)!=std::end(names);}
std::string initial(std::string_view p){if(p=="color")return "black";if(p=="font-size")return "16px";if(p=="font-family")return "serif";if(p=="font-style"||p=="font-weight"||p=="line-height")return "normal";if(p=="visibility")return "visible";if(p=="display")return "inline";if(p=="position")return "static";if(p=="box-sizing")return "content-box";if(p=="width"||p=="height")return "auto";if(p.rfind("margin-",0)==0||p.rfind("padding-",0)==0||p.rfind("border-",0)==0)return "0";return {};}
void resolveKeywords(std::unordered_map<std::string,Winner>&w,const ComputedStyle*parent){static constexpr std::string_view inheritedNames[]={"color","cursor","direction","font-family","font-size","font-style","font-weight","letter-spacing","line-height","text-align","text-indent","text-transform","visibility","white-space","word-spacing"};for(auto p:inheritedNames)if(parent)if(auto*v=parent->get(p)){auto&x=w[std::string(p)];if(!x.set)x={*v,false,0,0,true};}for(auto&[p,x]:w){if(!x.set)continue;auto k=lower(trim(x.value));if(k=="inherit"||(k=="unset"&&inherited(p))){auto*v=parent?parent->get(p):nullptr;x.value=v?*v:initial(p);}else if(k=="initial"||k=="unset")x.value=initial(p);}}
void computeNode(const dom::Element&e,const std::vector<const StyleSheet*>&sheets,const StyleResolver&r,const ComputedStyle*parent,std::unordered_map<const dom::Element*,ComputedStyle>&out){auto style=r.compute(e,sheets,parent);out.emplace(&e,style);for(auto&child:e.children())if(child->type()==dom::NodeType::Element)computeNode(static_cast<const dom::Element&>(*child),sheets,r,&style,out);}
}
std::vector<Token> Tokenizer::tokenize(std::string_view source) const {
    std::vector<Token> tokens;
    std::size_t position = 0;
    while (position < source.size()) {
        const std::size_t start = position;
        const char current = source[position];

        if (ws(current)) {
            while (position < source.size() && ws(source[position])) ++position;
            tokens.push_back({TokenType::Whitespace,
                std::string(source.substr(start, position - start)), start});
            continue;
        }

        if (current == '/' && position + 1 < source.size() && source[position + 1] == '*') {
            const auto close = source.find("*/", position + 2);
            position = close == std::string_view::npos ? source.size() : close + 2;
            tokens.push_back({TokenType::Whitespace, " ", start});
            continue;
        }

        if (current == '"' || current == '\'') {
            const char quote = current;
            ++position;
            std::string value;
            while (position < source.size() && source[position] != quote) {
                if (source[position] == '\\' && position + 1 < source.size()) ++position;
                value.push_back(source[position++]);
            }
            if (position < source.size()) ++position;
            tokens.push_back({TokenType::String, std::string(1, quote) + value + quote, start});
            continue;
        }

        if (current == '#' && position + 1 < source.size() && nameChar(source[position + 1])) {
            ++position;
            const auto nameStart = position;
            while (position < source.size() && nameChar(source[position])) ++position;
            tokens.push_back({TokenType::Hash,
                "#" + std::string(source.substr(nameStart, position - nameStart)), start});
            continue;
        }

        if (startName(current) ||
            (current == '-' && position + 1 < source.size() && nameChar(source[position + 1]))) {
            ++position;
            while (position < source.size() && nameChar(source[position])) ++position;
            tokens.push_back({TokenType::Ident,
                std::string(source.substr(start, position - start)), start});
            continue;
        }

        ++position;
        TokenType type = TokenType::Delim;
        switch (current) {
            case '.': type = TokenType::Dot; break;
            case ':': type = TokenType::Colon; break;
            case ',': type = TokenType::Comma; break;
            case '>': type = TokenType::Greater; break;
            case '{': type = TokenType::OpenBrace; break;
            case '}': type = TokenType::CloseBrace; break;
            case ';': type = TokenType::Semicolon; break;
            case '!': type = TokenType::Bang; break;
            case '[': type = TokenType::SquareOpen; break;
            case ']': type = TokenType::SquareClose; break;
            case '=': type = TokenType::Equals; break;
            default: break;
        }
        tokens.push_back({type, std::string(1, current), start});
    }
    tokens.push_back({TokenType::End, {}, source.size()});
    return tokens;
}
bool Selector::matches(const dom::Element&e)const{return matchSelector(*this,e);}
unsigned Selector::specificity()const noexcept{unsigned ids=0,classes=0,tags=0;for(auto&p:parts){if(!p.id.empty())++ids;classes+=unsigned(p.classes.size()+p.attributes.size()+p.pseudo_classes.size());if(!p.tag.empty()&&p.tag!="*")++tags;}return ids*10000u+classes*100u+tags;}
StyleSheet Parser::parse(std::string_view s)const{auto t=Tokenizer{}.tokenize(s);StyleSheet sheet;std::size_t p=0,order=0;while(p<t.size()&&t[p].type!=TokenType::End){while(p<t.size()&&(t[p].type==TokenType::Whitespace||t[p].type==TokenType::Semicolon))++p;if(p>=t.size()||t[p].type==TokenType::End)break;auto sb=p;while(p<t.size()&&t[p].type!=TokenType::OpenBrace&&t[p].type!=TokenType::End)++p;if(p>=t.size()||t[p].type!=TokenType::OpenBrace)break;auto se=p++;auto db=p;while(p<t.size()&&t[p].type!=TokenType::CloseBrace&&t[p].type!=TokenType::End)++p;auto de=p;if(p<t.size()&&t[p].type==TokenType::CloseBrace)++p;Rule r;r.selectors=selectorList(t,sb,se);r.declarations=parseDeclarations(t,db,de);r.source_order=order++;if(!r.selectors.empty()&&!r.declarations.empty())sheet.rules_.push_back(std::move(r));}return sheet;}
const std::string* ComputedStyle::get(std::string_view p)const noexcept{auto i=properties_.find(std::string(p));return i==properties_.end()?nullptr:&i->second;}
bool ComputedStyle::contains(std::string_view p)const noexcept{return get(p)!=nullptr;}
std::optional<Length> ComputedStyle::length(std::string_view p)const{auto*v=get(p);return v?parseLength(*v):std::nullopt;}
BoxModel ComputedStyle::boxModel()const{auto read=[this](const std::string&n,Length f={}){auto v=length(n);return v.value_or(f);};BoxModel b;b.width=read("width",{0,LengthUnit::Auto});b.height=read("height",{0,LengthUnit::Auto});b.margin={read("margin-top"),read("margin-right"),read("margin-bottom"),read("margin-left")};b.padding={read("padding-top"),read("padding-right"),read("padding-bottom"),read("padding-left")};b.border={read("border-top"),read("border-right"),read("border-bottom"),read("border-left")};if(auto*v=get("box-sizing"))b.box_sizing=*v;return b;}
ComputedStyle StyleResolver::compute(const dom::Element&e,const std::vector<const StyleSheet*>&sheets,const ComputedStyle*parent)const{std::unordered_map<std::string,Winner>w;std::size_t order=0;for(auto*sheet:sheets){if(!sheet)continue;for(auto&r:sheet->rules()){bool matched=false;unsigned spec=0;for(auto&s:r.selectors)if(s.matches(e)){matched=true;spec=std::max(spec,s.specificity());}if(matched)for(auto&d:r.declarations)apply(w,d,spec,order);++order;}}if(auto*style=e.getAttribute("style")){auto inlineSheet=Parser{}.parse(std::string("*{")+*style+"}");for(auto&r:inlineSheet.rules())for(auto&d:r.declarations)apply(w,d,1000000u,order++);}resolveKeywords(w,parent);ComputedStyle result;result.properties_={{"color","black"},{"font-size","16px"},{"box-sizing","content-box"},{"width","auto"},{"height","auto"}};for(auto&[p,v]:w)if(v.set)result.properties_[p]=std::move(v.value);return result;}
std::unordered_map<const dom::Element*,ComputedStyle> StyleResolver::computeTree(const dom::Document&d,const std::vector<const StyleSheet*>&sheets)const{std::unordered_map<const dom::Element*,ComputedStyle>out;if(auto*root=d.documentElement())computeNode(*root,sheets,*this,nullptr,out);return out;}
}
