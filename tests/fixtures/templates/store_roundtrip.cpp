#include "storage/library_store.h"
#include "resources/template_model.h"
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
using namespace pv;
#define CHECK(x) do { if (!(x)) throw std::runtime_error(#x); } while (0)
int main(int argc,char**argv) { try {
 CHECK(argc==4); ResourceValidationOptions validation; validation.normalizeTemplate=normalizeTemplate;
 LibraryStoreOptions opts; opts.recoveryValidation=validation; ResourceService service(validation);
 auto open=[&](const char* path){ ResourceIssues i; auto s=LibraryStore::open(std::filesystem::absolute(path),opts,i); for(auto& e:i.report().issues) std::cerr<<e.code<<" "<<e.message<<'\n'; CHECK(s && i.report().ok()); return s; };
 auto insert=[&](LibraryStore& s,const std::string& bytes,const char* op){ResourceIssues i; auto v=s.read(i); CHECK(v); auto p=service.preview(InlineResource{bytes},v->version,v->registry); for(auto& e:p.validation.issues) std::cerr<<e.code<<" "<<e.message<<'\n'; CHECK(p.validation.ok()); auto batch=service.pin(p.id,i); CHECK(batch); auto snap=batch->descriptors.root; OperationRequest req{{LibraryIdentity{s.rootId()},op},kLibraryCommitImportCommand,v->version.revision,p.id}; auto receipt=s.commitImport(req,batch,i); CHECK(receipt && receipt->state==CommitState::Committed); return snap;};
 std::ifstream f(argv[1],std::ios::binary); CHECK(f); std::string source{std::istreambuf_iterator<char>(f),{}};
 auto a=open(argv[2]); auto original=insert(*a,source,"import-first"); auto ref=original->ref(); auto bytes=original->canonicalBytes(); a.reset(); a=open(argv[2]); ResourceIssues i; auto av=a->read(i); CHECK(av); auto loaded=av->registry.exact(ref); CHECK(loaded && loaded->canonicalBytes()==bytes); a.reset();
 auto b=open(argv[3]); auto imported=insert(*b,loaded->canonicalBytes(),"import-second"); CHECK(imported->ref()==ref && imported->canonicalBytes()==bytes); b.reset(); b=open(argv[3]); auto bv=b->read(i); CHECK(bv); auto final=bv->registry.exact(ref); CHECK(final && final->canonicalBytes()==bytes); std::cout<<ref.id<<" "<<ref.contentHash<<" PASS\n";
 }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;} }
