/*
 * Mosaic — Apple disk image and filesystem unpacker implementation fragment
 * Copyright (C) 2026 seregonwar and Mosaic contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 * Changelog: 2026-08-27 initial implementation.
 *
 * Included only by AppleDiskUnpacker.cpp; kept separate to make the parser
 * audit surface small and format-specific.
 */

struct ApfsEntryView { std::span<const std::byte> key, value; };
struct BTreeLayout { std::uint32_t keySize=0,valSize=0; bool fixed=false; };

// APFS reserves object ID 1 as the parent sentinel for the root directory.
// The visible root directory itself is object ID 2; both IDs occur in valid
// directory records, so treating only ID 2 as a chain terminator rejects the
// volume's private metadata namespace.
constexpr std::uint64_t kApfsRootParentId = 1;
constexpr std::uint64_t kApfsRootDirectoryId = 2;

[[nodiscard]] Status parseBtreeNode(std::span<const std::byte> b, BTreeLayout inherited, std::vector<ApfsEntryView>& out, BTreeLayout& layout, bool& leaf) {
    if (b.size() < 96) return fail(ErrorCode::Corrupt, "APFS B-tree node too small");
    const auto flags = loadLE<std::uint16_t>(b, 32);
    leaf = (flags & 2u) != 0;
    layout = inherited;
    layout.fixed = (flags & 4u) != 0;
    const auto n=loadLE<std::uint32_t>(b,36);const auto toff=loadLE<std::uint16_t>(b,40),tlen=loadLE<std::uint16_t>(b,42);if(n>b.size()/4)return fail(ErrorCode::LimitExceeded,"APFS B-tree key count invalid");
    const bool root=(flags&1u)!=0;if(root){if(b.size()<40)return fail(ErrorCode::Corrupt,"APFS root footer missing");const auto foot=b.size()-40;layout.keySize=loadLE<std::uint32_t>(b,foot+8);layout.valSize=loadLE<std::uint32_t>(b,foot+12);}
    const std::size_t toc=56u+toff; if(toc>b.size()||tlen>b.size()-toc)return fail(ErrorCode::Bounds,"APFS B-tree TOC invalid");const std::size_t keyBase=toc+tlen;const std::size_t valBase=root?b.size()-40:b.size();out.clear();out.reserve(n);
    const std::size_t es=layout.fixed?4:8;if(static_cast<std::uint64_t>(n)*es>tlen)return fail(ErrorCode::Corrupt,"APFS B-tree TOC too short");
    for(std::uint32_t i=0;i<n;++i){const auto e=toc+i*es;const auto ko=loadLE<std::uint16_t>(b,e);std::uint16_t kl=layout.fixed?static_cast<std::uint16_t>(layout.keySize):loadLE<std::uint16_t>(b,e+2);const auto vo=loadLE<std::uint16_t>(b,e+(layout.fixed?2:4));std::uint16_t vl=layout.fixed?static_cast<std::uint16_t>(leaf?layout.valSize:8):loadLE<std::uint16_t>(b,e+6);if(keyBase>b.size()||ko>b.size()-keyBase||kl>b.size()-(keyBase+ko)||vo>valBase||vl>valBase-vo)return fail(ErrorCode::Bounds,"APFS B-tree entry invalid");const auto vs=valBase-vo;if(vl>vs)return fail(ErrorCode::Bounds,"APFS reversed value offset invalid");out.push_back({b.subspan(keyBase+ko,kl),b.subspan(vs,vl)});}return Status::ok();
}

struct ApfsContext { Source& src; std::uint32_t bs=4096; std::uint64_t xid=0; std::uint64_t omapTree=0; std::size_t maxDepth=64; };

[[nodiscard]] Status readBlock(ApfsContext& c,std::uint64_t p,std::vector<std::byte>& b){std::uint64_t o=0;if(!checkedMul(p,c.bs,o)||o>c.src.size()||c.bs>c.src.size()-o)return fail(ErrorCode::Bounds,"APFS block address invalid");b.resize(c.bs);return c.src.read(o,b);}

[[nodiscard]] Status omapResolve(ApfsContext& c,std::uint64_t oid,std::uint64_t& paddr){
    std::uint64_t nodeP=c.omapTree;BTreeLayout lay{16,16,true};for(std::size_t depth=0;depth<c.maxDepth;++depth){std::vector<std::byte>b;auto st=readBlock(c,nodeP,b);if(!st)return st;std::vector<ApfsEntryView> es;bool leaf=false;BTreeLayout got;st=parseBtreeNode(b,lay,es,got,leaf);if(!st)return st;lay=got;if(es.empty())return fail(ErrorCode::Corrupt,"APFS omap node empty");
        if(leaf){bool found=false;std::uint64_t bestX=0,bestP=0;for(auto&e:es){if(e.key.size()<16||e.value.size()<16)continue;const auto o=loadLE<std::uint64_t>(e.key,0),x=loadLE<std::uint64_t>(e.key,8);if(o==oid&&x<=c.xid&&(!found||x>=bestX)){const auto flags=loadLE<std::uint32_t>(e.value,0);if(flags&1u)continue;bestX=x;bestP=loadLE<std::uint64_t>(e.value,8);found=true;}}if(!found)return fail(ErrorCode::Corrupt,"APFS object not present in object map");paddr=bestP;return Status::ok();}
        std::size_t chosen=0;bool have=false;for(std::size_t i=0;i<es.size();++i){if(es[i].key.size()<16)continue;const auto o=loadLE<std::uint64_t>(es[i].key,0),x=loadLE<std::uint64_t>(es[i].key,8);if(o<oid||(o==oid&&x<=c.xid)){chosen=i;have=true;}else break;}if(!have)chosen=0;if(es[chosen].value.size()<8)return fail(ErrorCode::Corrupt,"APFS omap child missing");nodeP=loadLE<std::uint64_t>(es[chosen].value,0);
    }return fail(ErrorCode::LimitExceeded,"APFS omap depth cap exceeded");}

struct ApfsInode {std::uint64_t parent=0,privateId=0,size=0;std::uint16_t mode=0;};
struct ApfsDir {std::uint64_t parent=0,child=0;std::uint16_t flags=0;std::string name;};
struct ApfsExtent {std::uint64_t logical=0,length=0,paddr=0;};

[[nodiscard]] std::uint64_t inodeDstreamSize(std::span<const std::byte> v){if(v.size()<96)return 0;const auto n=loadLE<std::uint16_t>(v,92),used=loadLE<std::uint16_t>(v,94);const std::size_t table=96;if(n>128||static_cast<std::size_t>(n)*4u>v.size()-table)return 0;std::size_t data=table+n*4u;std::uint64_t consumed=0;for(std::uint16_t i=0;i<n;++i){const auto e=table+i*4u;const auto type=std::to_integer<unsigned char>(v[e]);const auto sz=loadLE<std::uint16_t>(v,e+2);const auto aligned=(static_cast<std::uint64_t>(sz)+7u)&~7ull;if(data>v.size()||sz>v.size()-data)return 0;if(type==8&&sz>=8)return loadLE<std::uint64_t>(v,data);if(!checkedAdd(consumed,aligned,consumed)||consumed>used+8ull)return 0;data+=static_cast<std::size_t>(aligned);}return 0;}

[[nodiscard]] std::string apfsDrecName(std::span<const std::byte> k){if(k.size()<10)return{};if(k.size()>=12){const auto packed=loadLE<std::uint32_t>(k,8);const auto n=packed&0x3ffu;if(n>0&&n<=k.size()-12){std::size_t len=n;if(len&&k[12+len-1]==std::byte{0})--len;return std::string(reinterpret_cast<const char*>(k.data()+12),len);}}const auto n=loadLE<std::uint16_t>(k,8);if(n>0&&n<=k.size()-10){std::size_t len=n;if(len&&k[10+len-1]==std::byte{0})--len;return std::string(reinterpret_cast<const char*>(k.data()+10),len);}return{};}

[[nodiscard]] Status unpackApfs(Source& src,const std::filesystem::path& dest,const UnpackOptions& opt,UnpackReport& rep){
    std::array<std::byte,4096> first{};auto st=src.read(0,first);if(!st)return st;if(loadLE<std::uint32_t>(first,32)!=kNXSB)return fail(ErrorCode::InvalidFormat,"APFS container magic missing");const auto bs=loadLE<std::uint32_t>(first,36);if(bs<4096||bs>65536||!std::has_single_bit(bs))return fail(ErrorCode::Corrupt,"APFS block size invalid");
    std::vector<std::byte> nx(bs);st=src.read(0,nx);if(!st)return st;std::uint64_t xid=loadLE<std::uint64_t>(nx,16);const auto descBlocks=loadLE<std::uint32_t>(nx,104)&0x7fffffffu;const auto descBase=loadLE<std::uint64_t>(nx,112);if(descBlocks&&descBlocks<=4096){for(std::uint32_t i=0;i<descBlocks;++i){std::uint64_t p=0;if(!checkedAdd(descBase,i,p))break;ApfsContext tmp{src,bs,xid,0,opt.maxTreeDepth};std::vector<std::byte> b;
            const auto checkpointRead = readBlock(tmp, p, b);
            if (checkpointRead && b.size() >= 40 && loadLE<std::uint32_t>(b,32) == kNXSB && loadLE<std::uint64_t>(b,16) >= xid) {
                nx = std::move(b);
                xid = loadLE<std::uint64_t>(nx,16);
            }}}
    const auto omapOid=loadLE<std::uint64_t>(nx,160);const auto maxfs=std::min<std::uint32_t>(loadLE<std::uint32_t>(nx,180),100u);if(!omapOid||!maxfs)return fail(ErrorCode::Corrupt,"APFS container has no object map or volumes");ApfsContext container{src,bs,xid,0,opt.maxTreeDepth};std::vector<std::byte>om;st=readBlock(container,omapOid,om);if(!st)return st;if(om.size()<64)return fail(ErrorCode::Corrupt,"APFS object map object too small");container.omapTree=loadLE<std::uint64_t>(om,48);if(!container.omapTree)return fail(ErrorCode::Corrupt,"APFS object map tree missing");
    std::uint64_t volP=0;for(std::uint32_t i=0;i<maxfs;++i){const auto vo=loadLE<std::uint64_t>(nx,184u+i*8u);if(!vo)continue;st=omapResolve(container,vo,volP);if(st)break;}if(!st)return st;std::vector<std::byte>vol;st=readBlock(container,volP,vol);if(!st)return st;if(loadLE<std::uint32_t>(vol,32)!=kAPSB)return fail(ErrorCode::Corrupt,"APFS volume superblock missing");const auto fsFlags=loadLE<std::uint64_t>(vol,256);if(fsFlags&1ull)return fail(ErrorCode::Unsupported,"encrypted APFS volumes are not supported");
    const auto volOmapOid=loadLE<std::uint64_t>(vol,128),rootOid=loadLE<std::uint64_t>(vol,136);const auto volXid=loadLE<std::uint64_t>(vol,16);if(!volOmapOid||!rootOid)return fail(ErrorCode::Corrupt,"APFS volume roots missing");ApfsContext vc{src,bs,volXid,0,opt.maxTreeDepth};st=readBlock(vc,volOmapOid,om);if(!st)return st;vc.omapTree=loadLE<std::uint64_t>(om,48);std::uint64_t rootP=0;st=omapResolve(vc,rootOid,rootP);if(!st)return st;
    std::unordered_map<std::uint64_t,ApfsInode> inodes;std::vector<ApfsDir> dirs;std::unordered_map<std::uint64_t,std::vector<ApfsExtent>> extents;std::size_t records=0;BTreeLayout layout{};
    std::function<Status(std::uint64_t,std::size_t,BTreeLayout)> walk=[&](std::uint64_t p,std::size_t depth,BTreeLayout inherited)->Status{if(depth>=opt.maxTreeDepth)return fail(ErrorCode::LimitExceeded,"APFS fs-tree depth cap exceeded");std::vector<std::byte>b;auto q=readBlock(vc,p,b);if(!q)return q;std::vector<ApfsEntryView> es;bool leaf=false;BTreeLayout got;q=parseBtreeNode(b,inherited,es,got,leaf);if(!q)return q;if(!leaf){for(auto&e:es){if(e.value.size()<8)return fail(ErrorCode::Corrupt,"APFS fs-tree child missing");const auto childOid=loadLE<std::uint64_t>(e.value,0);std::uint64_t cp=0;q=omapResolve(vc,childOid,cp);if(!q)return q;q=walk(cp,depth+1,got);if(!q)return q;}return Status::ok();}
        for(auto&e:es){if(++records>opt.maxRecords)return fail(ErrorCode::LimitExceeded,"APFS record cap exceeded");if(e.key.size()<8)continue;const auto raw=loadLE<std::uint64_t>(e.key,0),oid=raw&kApfsOidMask,type=raw>>kApfsTypeShift;if(type==3&&e.value.size()>=92){ApfsInode in;in.parent=loadLE<std::uint64_t>(e.value,0);in.privateId=loadLE<std::uint64_t>(e.value,8);in.mode=loadLE<std::uint16_t>(e.value,80);in.size=inodeDstreamSize(e.value);inodes[oid]=in;}
            else if(type==9&&e.value.size()>=18){auto name=apfsDrecName(e.key);if(!name.empty())dirs.push_back({oid,loadLE<std::uint64_t>(e.value,0),loadLE<std::uint16_t>(e.value,16),std::move(name)});}
            else if(type==8&&e.key.size()>=16&&e.value.size()>=24){const auto logical=loadLE<std::uint64_t>(e.key,8),lf=loadLE<std::uint64_t>(e.value,0);const auto len=lf&0x00ffffffffffffffull;const auto pa=loadLE<std::uint64_t>(e.value,8);if(len)extents[oid].push_back({logical,len,pa});}
        }return Status::ok();};
    st=walk(rootP,0,layout);if(!st)return st;std::unordered_map<std::uint64_t,const ApfsDir*> byChild;for(const auto&d:dirs)if(d.child!=kApfsRootDirectoryId)byChild[d.child]=&d;
    auto isPrivateNamespace=[&](std::uint64_t id){for(std::size_t dep=0;dep<opt.maxPathDepth;++dep){const auto it=byChild.find(id);if(it==byChild.end())return false;if(it->second->parent==kApfsRootParentId)return true;if(it->second->parent==kApfsRootDirectoryId)return false;id=it->second->parent;}return false;};
    std::uint64_t totalBytes=0;for(const auto&[id,inode]:inodes){if(isPrivateNamespace(id))continue;if((inode.mode&0170000u)==0100000u&&!checkedAdd(totalBytes,inode.size,totalBytes))return fail(ErrorCode::Bounds,"APFS file size total overflow");}if(opt.progress)opt.progress(0,totalBytes);std::error_code ec;std::filesystem::create_directories(dest,ec);if(ec)return fail(ErrorCode::Io,"cannot create APFS destination");
    auto pathFor=[&](std::uint64_t id,std::filesystem::path&p)->Status{std::vector<std::string>c;for(std::size_t dep=0;dep<opt.maxPathDepth;++dep){auto it=byChild.find(id);if(it==byChild.end())return fail(ErrorCode::Corrupt,"APFS directory chain broken at object "+std::to_string(id));if(!safeComponent(it->second->name))return fail(ErrorCode::UnsafePath,"unsafe APFS path component");c.push_back(it->second->name);if(it->second->parent==kApfsRootDirectoryId||it->second->parent==kApfsRootParentId)break;id=it->second->parent;if(dep+1==opt.maxPathDepth)return fail(ErrorCode::LimitExceeded,"APFS path depth cap exceeded");}p=dest;for(auto it=c.rbegin();it!=c.rend();++it)p/=*it;return Status::ok();};
    for(const auto&d:dirs){if(d.child==kApfsRootDirectoryId||d.name.empty()||isPrivateNamespace(d.child))continue;std::filesystem::path p;st=pathFor(d.child,p);if(!st)return st;const auto ii=inodes.find(d.child);const std::uint16_t mode=ii==inodes.end()?0:ii->second.mode;const bool isDir=(d.flags&0x0f)==4||(mode&0170000u)==0040000u;if(isDir){std::filesystem::create_directories(p,ec);if(ec)return fail(ErrorCode::Io,"cannot create APFS directory");++rep.directories;continue;}if((mode&0170000u)==0120000u){rep.warnings.push_back("APFS symlink xattr extraction is not yet implemented; skipped: "+p.filename().string());continue;}if(ii==inodes.end())continue;auto ex=extents.find(ii->second.privateId);if(ex==extents.end()&&ii->second.size!=0)return fail(ErrorCode::Corrupt,"APFS file has no data extents");std::vector<std::pair<std::uint64_t,std::uint64_t>> ranges;if(ex!=extents.end()){auto vec=ex->second;std::sort(vec.begin(),vec.end(),[](auto&a,auto&b){return a.logical<b.logical;});std::uint64_t expected=0;for(auto&x:vec){if(x.logical!=expected)return fail(ErrorCode::Unsupported,"sparse APFS files are not supported by this extractor");std::uint64_t o=0;if(!checkedMul(x.paddr,bs,o)||o>src.size()||x.length>src.size()-o)return fail(ErrorCode::Bounds,"APFS file extent invalid");ranges.push_back({o,x.length});expected+=x.length;}}st=writeFile(p,src,ranges,ii->second.size,totalBytes,opt,rep);if(!st)return st;}
    if(opt.progress)opt.progress(totalBytes,totalBytes);
    return Status::ok();
}
