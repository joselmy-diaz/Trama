%name MarkupParser
%token_prefix MARKUP_TOKEN_
%token_type {MarkupToken}
%extra_argument {MarkupDocument *document}
%include {
#include "markup.h"
}
%syntax_error {
    markup_set_error(document, TOKEN.line, "sintaxis de marcado invalida");
}
%parse_failure {
    if (!document->failed) {
        markup_set_error(document, 0, "no se pudo analizar el documento");
    }
}
%stack_overflow {
    markup_set_error(document, 0, "documento demasiado anidado");
}

%type nodes {MarkupNode *}
%type node {MarkupNode *}
%type attributes {MarkupAttributes}

document ::= nodes(N). {
    document->root = N;
}

nodes(A) ::= . {
    A = NULL;
}

nodes(A) ::= nodes(B) node(C). {
    A = markup_append_node(B, C);
}

node(A) ::= TEXT(T). {
    A = markup_make_text(document, T);
}

node(A) ::= LT NAME(N) attributes(AT) GT nodes(CH) LT SLASH NAME(CN) GT. {
    A = markup_make_element(document, N, AT, CH, &CN);
}

node(A) ::= LT NAME(N) attributes(AT) SLASH GT. {
    A = markup_make_element(document, N, AT, NULL, NULL);
}

attributes(A) ::= . {
    A.count = 0;
}

attributes(A) ::= attributes(B) NAME(N) EQUAL STRING(V). {
    A = B;
    markup_attributes_add(document, &A, N, V);
}
