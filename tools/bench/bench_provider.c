// bench_provider.c: host backend enumeration and runtime lifecycle throughput.
#include "bench_common.h"
#include "../../tests/host/fake_engines.h"
#include <string.h>

static const hk_engine_vtable_t dummy_vtable = {
    .capabilities = {
        .engine_id = "dummy-provider", .backend_group = "dummy-provider",
        .display_name = "Dummy",
        .target_kinds = HK_TARGET_KIND_BIT(HK_TARGET_FUNCTION_ADDRESS),
        .achievable_reach = HK_REACH_ENTRYPOINT,
        .certified_architectures = HK_ENGINE_ARCHITECTURE_ARM64,
        .minimum_ios_version = HK_ENGINE_IOS_VERSION(15, 0, 0),
    },
    .prepare = fake_prepare, .commit = fake_commit,
};

static hk_runtime_t *g_rt=NULL;
static bool enum_noop(void *c, hk_string_view_t a, hk_string_view_t b){(void)c;(void)a;(void)b; return true;}
static void bench_enumerate2(void *ctx){ (void)ctx; hk_runtime_enumerate_backends(g_rt, enum_noop, NULL); }

static void bench_create_release(void *ctx){
    (void)ctx;
    hk_runtime_t *rt=NULL;
    hk_runtime_create(NULL,&rt);
    hk_runtime_register_engine(rt,&dummy_vtable,NULL);
    hk_runtime_release(rt);
}

int main(int argc, char **argv){
    size_t iters=20000, warmup=200;
    for(int i=1;i<argc;i++){
        if(strcmp(argv[i],"--iters")==0 && i+1<argc) iters=(size_t)atoi(argv[++i]);
        if(strcmp(argv[i],"--warmup")==0 && i+1<argc) warmup=(size_t)atoi(argv[++i]);
    }
    hk_runtime_create(NULL,&g_rt);
    hk_runtime_register_engine(g_rt,&dummy_vtable,NULL);
    hk_bench_run("enumerate_backends", bench_enumerate2, NULL, warmup, iters, 1);
    hk_bench_run("runtime_create+release", bench_create_release, NULL, warmup, iters/10 ? iters/10 : 1, 1);
    hk_runtime_release(g_rt);
    return 0;
}
