package Logos::Generator::hookkit::Method;
use strict;
use parent qw(Logos::Generator::internal::Method);
use Logos::Generator::hookkit::Generator ();

sub _hk_stable_hook_id {
    my ($class, $selector) = @_;
    $class //= ""; $selector //= "";
    return "logos.hook" if $class eq "" || $selector eq "";
    my $safe_class = $class; $safe_class =~ s/\./_/g; $safe_class =~ s/:/_/g; $safe_class =~ s/[^A-Za-z0-9_.\-]/_/g;
    my $safe_sel = $selector; $safe_sel =~ s/\./_/g; $safe_sel =~ s/:/_/g; $safe_sel =~ s/[^A-Za-z0-9_.\-]/_/g;
    return Logos::Generator::hookkit::Generator::stable_id("logos.hook.$safe_class.$safe_sel", "$class:$selector");
}

sub initializers {
    my $self = shift;
    my $method = shift;
    my $cgen = Logos::Generator::for($method->class);
    my $classvar = ($method->scope eq "+" ? $cgen->metaVariable : $cgen->variable);
    my $isMeta = ($method->scope eq "+" ? 1 : 0);
    my $class_name = eval { $method->class->name } // "";
    my $selector = eval { $method->selector } // "";
    my $stable_id = _hk_stable_hook_id($class_name, $selector);
    my $r = "{ ";
    if (!$method->isNew) {
        # Inheritance requires both hook_inheritance=allow_inherited and the
        # method's hookkit:allow_inherited annotation.
        my $allow_inherited = (($main::CONFIG{hook_inheritance} // "local_only") eq "allow_inherited"
            && $method->{_hookkit_allow_inherited}) ? 1 : 0;
        $r .= "(void)_hk_hookkit_hook_message(\"$stable_id\", ".$classvar.", ".$self->selectorRef($method->selector).", (IMP)&".$self->newFunctionName($method).", (IMP*)&".$self->originalFunctionName($method).", ".$isMeta.", ".$allow_inherited.");";
    } else {
        if (!$method->type) {
            $r .= "char _typeEncoding[1024]; unsigned int i = 0; ";
            for ($method->return, "id", "SEL", @{$method->argtypes}) {
                my $typeEncoding = Logos::Method::typeEncodingForArgType($_);
                if (defined $typeEncoding) {
                    my @typeEncodingBits = split(//, $typeEncoding);
                    my $i = 0;
                    for my $char (@typeEncodingBits) {
                        $r .= "_typeEncoding[i".($i > 0 ? " + $i" : "")."] = '$char'; ";
                        $i++;
                    }
                    $r .= "i += ".(scalar @typeEncodingBits)."; ";
                } else {
                    $r .= "memcpy(_typeEncoding + i, \@encode($_), strlen(\@encode($_))); i += strlen(\@encode($_)); ";
                }
            }
            $r .= "_typeEncoding[i] = '\\0'; ";
        } else {
            $r .= "const char *_typeEncoding = \"".$method->type."\"; ";
        }
        $r .= "class_addMethod(".$classvar.", ".$self->selectorRef($method->selector).", (IMP)&".$self->newFunctionName($method).", _typeEncoding); ";
    }
    $r .= "}";
    return $r;
}

1;
