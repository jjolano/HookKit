package Logos::Generator::hookkit::Generator;
use strict;
use parent qw(Logos::Generator::Base::Generator);
use Digest::MD5 'md5_hex';

sub stable_id {
    my ($base, $key) = @_;
    my $hash = substr(md5_hex($key), 0, 8);
    my $id = "$base.$hash";
    if (length($id) >= 64) {
        my $keep = 63 - length($hash) - 1;
        $base = substr($base, 0, $keep);
        $base =~ s/[._\-]+$//;
        $id = "$base.$hash";
    }
    return $id;
}

sub findPreamble {
    # The base check looks for logos/logos.h, which Logos includes in every
    # %hook file; report absent so preamble() emits the HookKit includes.
    return 0;
}

sub preamble {
    my $self = shift;
    my $skipIncludes = shift;
    if ($skipIncludes) {
        return $self->SUPER::preamble();
    } else {
        return join("\n", ($self->SUPER::preamble(),
            "#include <HookKit/HookKit.h>",
            "#include <HookKit/HookKitObjC.h>",
            "#include <objc/runtime.h>",
            "#include <pthread.h>",
            "#include <string.h>",
        ));
    }
}

sub staticDeclarations {
    my $self = shift;
    return join("\n", ($self->SUPER::staticDeclarations(),
        "__asm__(\".linker_option \\\"-framework\\\", \\\"HookKit\\\"\");",
        "",
        "// HookKit runtime singleton for Logos %hook, created on first use",
        "static hk_runtime_t *_hk_hookkit_rt = NULL;",
        "static pthread_once_t _hk_hookkit_once = PTHREAD_ONCE_INIT;",
        "static void _hk_hookkit_rt_init(void) {",
        "    hk_runtime_config_t _c; memset(&_c, 0, sizeof(_c));",
        "    _c.struct_size = sizeof(_c); _c.struct_version = HK_ABI_VERSION_3_0;",
        "    _c.install_context = HK_INSTALL_CONTEXT_EARLY_PROCESS;",
        "    (void)hk_runtime_create(&_c, &_hk_hookkit_rt);",
        "}",
        "static inline hk_runtime_t *_hk_hookkit_runtime(void) {",
        "    (void)pthread_once(&_hk_hookkit_once, _hk_hookkit_rt_init);",
        "    return _hk_hookkit_rt;",
        "}",
        "// Prefer the framework-wide runtime; fall back to the per-TU singleton.",
        "__attribute__((unused)) static inline hk_runtime_t *_hk_hookkit_shared_runtime(void) {",
        "    extern hk_runtime_t *hk_shared_runtime(void);",
        "    hk_runtime_t *r = hk_shared_runtime();",
        "    return r ? r : _hk_hookkit_runtime();",
        "}",
        "__attribute__((unused)) static int _hk_hookkit_hook_message(const char *_stable_hook_id, Class _cls, SEL _sel, IMP _new, IMP *_old, int _isMeta, int _allowInherited) {",
        "    if (!_cls || !_sel || !_new) return -1;",
        "    hk_runtime_t *_rt = _hk_hookkit_shared_runtime(); if (!_rt) return -1;",
        "    hk_plan_t *_plan = NULL; if (hk_plan_create(_rt, NULL, &_plan) != HK_STATUS_OK || !_plan) return -1;",
        "    hk_objc_target_t _t = _isMeta ? hk_objc_class_method(_cls, _sel) : hk_objc_instance_method(_cls, _sel);",
        "    if (_allowInherited) _t.inheritance_policy = HK_OBJC_ALLOW_INHERITED_OVERRIDE;",
        "    const char *_sid = (_stable_hook_id && _stable_hook_id[0]) ? _stable_hook_id : \"logos.hook\";",
        "    hk_hook_spec_t _spec; hk_objc_spec_init(&_spec, _sid, _t, (void*)_new);",
        "    _spec.original_requirement = _old ? HK_ORIGINAL_DIRECT_PREDECESSOR : HK_ORIGINAL_NONE;",
        "    hk_hook_t *_hook = NULL; if (hk_plan_add_hook(_plan, &_spec, &_hook) != HK_STATUS_OK) { hk_plan_release(_plan); return -1; }",
        "    if (hk_plan_analyze(_plan, NULL) != HK_STATUS_OK) { hk_plan_release(_plan); return -1; }",
        "    hk_hook_result_t _prepared; memset(&_prepared,0,sizeof(_prepared)); _prepared.struct_size=sizeof(_prepared); _prepared.struct_version=HK_ABI_VERSION_3_0;",
        "    if (hk_hook_copy_result(_hook,&_prepared)!=HK_STATUS_OK || _prepared.outcome!=HK_OUTCOME_ANALYZED) { hk_plan_release(_plan); return -1; }",
        "    if (hk_plan_prepare(_plan, NULL) != HK_STATUS_OK) { hk_plan_release(_plan); return -1; }",
        "    if (hk_hook_copy_result(_hook,&_prepared)!=HK_STATUS_OK || _prepared.outcome!=HK_OUTCOME_PREPARED) { hk_plan_release(_plan); return -1; }",
        "    if (_old) { if (!_prepared.continuation.address) { hk_plan_release(_plan); return -1; } *_old=(IMP)_prepared.continuation.address; }",
        "    if (hk_plan_commit(_plan, NULL) != HK_STATUS_OK) { hk_plan_release(_plan); return -1; }",
        "    int _ok = -1; if (_hook) { hk_hook_result_t _r; memset(&_r,0,sizeof(_r)); _r.struct_size=sizeof(_r); _r.struct_version=HK_ABI_VERSION_3_0;",
        "        if (hk_hook_copy_result(_hook,&_r)==HK_STATUS_OK && (_r.outcome==HK_OUTCOME_ACTIVE||_r.outcome==HK_OUTCOME_ALREADY_ACTIVE)) {",
        "            _ok=0; if (_old) { void *_o=(void*)hk_original_slot_load(hk_hook_original_slot(_hook)); if(!_r.original_available || !_o) { _ok=-1; } else if (_o != (void*)_prepared.continuation.address) *_old=(IMP)_o; }",
        "        }",
        "    }",
        "    hk_plan_release(_plan); return _ok;",
        "}",
        "__attribute__((unused)) static int _hk_hookkit_hook_function(const char *_stable_hook_id, void *_sym, void *_rep, void **_out) {",
        "    if (!_sym || !_rep) return -1;",
        "    hk_runtime_t *_rt = _hk_hookkit_shared_runtime(); if (!_rt) return -1;",
        "    hk_plan_t *_plan = NULL; if (hk_plan_create(_rt, NULL, &_plan) != HK_STATUS_OK || !_plan) return -1;",
        "    hk_hook_spec_t _spec; memset(&_spec,0,sizeof(_spec)); _spec.struct_size=sizeof(_spec); _spec.struct_version=HK_ABI_VERSION_3_0;",
        "    _spec.stable_hook_id=(_stable_hook_id && _stable_hook_id[0]) ? _stable_hook_id : \"logos.func\"; _spec.target_kind=HK_TARGET_FUNCTION_ADDRESS;",
        "    _spec.target.address.struct_size=sizeof(_spec.target.address); _spec.target.address.struct_version=HK_ABI_VERSION_3_0;",
        "    _spec.target.address.address=(uintptr_t)_sym; _spec.replacement=_rep;",
        "    _spec.required_reach=HK_REACH_ENTRYPOINT; _spec.original_requirement=HK_ORIGINAL_CALLABLE_CONTINUATION;",
        "    _spec.continuation_policy=HK_CONTINUATION_ANY; _spec.availability=HK_AVAILABILITY_REQUIRED_NOW; _spec.role=HK_OPERATION_MANDATORY;",
        "    hk_hook_t *_hook=NULL; if(hk_plan_add_hook(_plan,&_spec,&_hook)!=HK_STATUS_OK){hk_plan_release(_plan);return -1;}",
        "    (void)hk_plan_analyze(_plan,NULL);(void)hk_plan_prepare(_plan,NULL);(void)hk_plan_commit(_plan,NULL);",
        "    int _ok=-1; if(_hook){hk_hook_result_t _r; memset(&_r,0,sizeof(_r)); _r.struct_size=sizeof(_r); _r.struct_version=HK_ABI_VERSION_3_0;",
        "        if(hk_hook_copy_result(_hook,&_r)==HK_STATUS_OK && (_r.outcome==HK_OUTCOME_ACTIVE||_r.outcome==HK_OUTCOME_ALREADY_ACTIVE)){_ok=0; if(_out){void *_o=(void*)hk_original_slot_load(hk_hook_original_slot(_hook)); if(_o) *_out=_o;}}}",
        "    hk_plan_release(_plan); return _ok;",
        "}",
        "",
    ));
}

1;
