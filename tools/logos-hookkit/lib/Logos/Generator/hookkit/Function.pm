package Logos::Generator::hookkit::Function;
use strict;
use parent qw(Logos::Generator::Base::Function);
use Logos::Generator::hookkit::Generator ();

sub _hk_stable_func_id {
    my ($sym) = @_;
    $sym //= "";
    $sym =~ s/^\s+//; $sym =~ s/\s+$//;
    return "logos.func" if $sym eq "";
    my $safe = $sym;
    $safe =~ s/^\s*\(void\s*\*\s*\)\s*//;
    $safe =~ s/^\s*&\s*//;
    $safe =~ s/\./_/g; $safe =~ s/:/_/g; $safe =~ s/[^A-Za-z0-9_.\-]/_/g;
    $safe =~ s/__+/_/g; $safe =~ s/^_+//; $safe =~ s/_+$//;
    $safe = "sym" if $safe eq "";
    return Logos::Generator::hookkit::Generator::stable_id("logos.func.$safe", $sym);
}

sub initializers {
    my $self = shift;
    my $function = shift;
    my $sym = $self->_initExpression($function);
    $sym =~ s/^\(void\s*\*\)//;
    $sym =~ s/^\s*//;
    my $stable_id = _hk_stable_func_id($sym);
    my $r = "{ ";
    $r .= "(void)_hk_hookkit_hook_function(\"$stable_id\", (void*)(".$sym."), (void*)&".$self->newFunctionName($function).", (void**)&".$self->originalFunctionName($function).");";
    $r .= " }";
    return $r;
}

1;
