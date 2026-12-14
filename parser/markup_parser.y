%name MarkupParser
%token_prefix MARKUP_TOKEN_
%token_type {MarkupToken}
%extra_argument {MarkupDocument *document}
%include {
#include "markup.h"
}
%syntax_error {
    markup_set_error(document, TOKEN.line, "invalid markup syntax");
}
%parse_failure {
    if (!document->failed) {
        markup_set_error(document, 0, "could not parse the document");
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
    A = markup_make_source_text(document, T);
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

// Sin valor (<text selectable>, <row p-4>): vale "true".
attributes(A) ::= attributes(B) NAME(N). {
    static const char true_text[] = "true";
    A = B;
    markup_attributes_add(document, &A, N, (MarkupToken){ true_text, 4, N.line });
}

attributes(A) ::= attributes(B) NAME(N) EQUAL STRING(V). {
    A = B;
    markup_attributes_add(document, &A, N, V);
}
