#pragma once
#include "storage_profile.hpp"
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QSet>
#include <array>
#include <vector>
#include <utility>
namespace directory_footprint {
using Counts=std::array<storage_profile::Count,3>;
inline constexpr std::size_t max_nodes=20;
inline constexpr qsizetype max_units=1024;
struct Node{QString path;int parent=-1;Counts counts{};bool truncated{};};
inline bool component(const QString& s);
struct Tree{
    std::vector<Node> nodes{{{},-1,{},false}};
    qsizetype units{};
    int enter(const QString& relative,int parent){
        if(parent<0||static_cast<std::size_t>(parent)>=nodes.size())return -1;
        auto& p=nodes[static_cast<std::size_t>(parent)];
        const auto prefix=p.path.isEmpty()?QString():p.path+"/";
        if(nodes.size()>=max_nodes||relative.size()>256||relative.size()>max_units-units||
           !relative.startsWith(prefix)||!component(relative.mid(prefix.size()))){
            p.truncated=true;return parent;
        }
        for(const auto& existing:nodes)if(existing.path.compare(relative,Qt::CaseInsensitive)==0){p.truncated=true;return parent;}
        units+=relative.size();nodes.push_back({relative,parent,{},false});
        return static_cast<int>(nodes.size()-1);
    }
    bool add(int index,unsigned family,quint64 size){
        if(index<0)return true;
        if(family>=3||static_cast<std::size_t>(index)>=nodes.size())return false;
        const storage_profile::Count value{1,size};
        for(int i=index;i>=0;i=nodes[static_cast<std::size_t>(i)].parent)
            if(!nodes[static_cast<std::size_t>(i)].counts[family].can_merge(value))return false;
        for(int i=index;i>=0;i=nodes[static_cast<std::size_t>(i)].parent)
            nodes[static_cast<std::size_t>(i)].counts[family].merge(value);
        return true;
    }
    QJsonArray json()const{
        QJsonArray out;
        for(const auto& n:nodes){
            QJsonArray counts;for(const auto& c:n.counts)counts.append(QJsonArray{static_cast<qint64>(c.files),static_cast<qint64>(c.bytes)});
            out.append(QJsonObject{{"path",n.path},{"parent",n.parent},{"types",counts},{"truncated",n.truncated}});
        }
        return out;
    }
};
inline bool component(const QString& s){
    if(s.isEmpty()||s=="."||s==".."||s.endsWith('.')||s.endsWith(' '))return false;
    for(auto c:s)if(c.unicode()<32||c=='\\'||c==':'||c=='/'||c=='*'||c=='?'||c=='"'||c=='<'||c=='>'||c=='|')return false;
    return true;
}
inline bool pair(const QJsonValue& v,storage_profile::Count& out){
    const auto a=v.toArray();if(a.size()!=2)return false;
    const auto n=a[0].toInteger(-1),b=a[1].toInteger(-1);
    if(n<0||n>2000000||b<0||(!n&&b))return false;
    out={static_cast<storage_profile::u64>(n),static_cast<storage_profile::u64>(b)};return true;
}
inline bool parse(const QJsonObject& record,Tree& tree){
    const auto raw=record.value("directories").toArray(),types=record.value("types").toArray();
    if(raw.isEmpty()||raw.size()>static_cast<qsizetype>(max_nodes)||types.size()!=3)return false;
    Tree out;out.nodes.clear();QSet<QString> seen;
    std::vector<Counts> children(static_cast<std::size_t>(raw.size()));
    for(qsizetype i=0;i<raw.size();++i){
        const auto row=raw[i].toObject();const auto path=row.value("path").toString();const auto counts=row.value("types").toArray();
        const auto parent=row.value("parent").toInteger(-2);
        if(!row.value("path").isString()||!row.value("truncated").isBool()||counts.size()!=3||
           path.size()>256||path.size()>max_units-out.units||seen.contains(path.toCaseFolded()))return false;
        if(i==0){if(!path.isEmpty()||parent!=-1)return false;}
        else{
            if(parent<0||parent>=i)return false;
            const auto& p=out.nodes[static_cast<std::size_t>(parent)].path;
            const auto prefix=p.isEmpty()?QString():p+"/";
            if(!path.startsWith(prefix)||!component(path.mid(prefix.size())))return false;
        }
        Node n{path,static_cast<int>(parent),{},row.value("truncated").toBool()};
        for(std::size_t k=0;k<3;++k){
            if(!pair(counts[static_cast<qsizetype>(k)],n.counts[k]))return false;
            if(parent>=0&&!children[static_cast<std::size_t>(parent)][k].merge(n.counts[k]))return false;
        }
        seen.insert(path.toCaseFolded());out.units+=path.size();out.nodes.push_back(n);
    }
    for(std::size_t k=0;k<3;++k){
        storage_profile::Count expected;const auto v=types[static_cast<qsizetype>(k)].toObject();
        if(!pair(QJsonArray{v.value("files"),v.value("bytes")},expected)||expected!=out.nodes.front().counts[k])return false;
    }
    for(std::size_t i=0;i<out.nodes.size();++i)for(std::size_t k=0;k<3;++k)
        if(children[i][k].files>out.nodes[i].counts[k].files||children[i][k].bytes>out.nodes[i].counts[k].bytes)return false;
    tree=std::move(out);return true;
}
inline bool valid(const QJsonObject& roots){
    for(auto it=roots.begin();it!=roots.end();++it){Tree t;if(!parse(it.value().toObject(),t))return false;}
    return true;
}
}
