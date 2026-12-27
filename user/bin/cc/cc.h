// cc: a compiler for ANSI C (C89), with a preprocessor and a linker of its own.
//
//   pp.c     text to tokens; macros and #directives
//   type.c   types, and what may be converted to what
//   parse.c  declarations and statements, to trees
//   expr.c   expressions, to trees; constants are folded on the way
//   gen.c    trees to 386 machine code
//   obj.c    writes object files (ELF)
//   link.c   object files and libraries to programs
//
// It is written in the C that it compiles, and is tested on its own source.
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LEN(a) ((int)(sizeof(a) / sizeof *(a)))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define MIN(a, b) ((a) < (b) ? (a) : (b))

typedef struct name Name;
typedef struct tok Tok;
typedef struct type Type;
typedef struct sym Sym;
typedef struct node Node;

// ---- main.c
void *alloc(int n); // zeroed, and never freed
char *copy_text(const char *s, int n);
char *format(const char *fmt, ...);
void fail(const char *fmt, ...); // stops at once
void error_at(Tok *t, const char *fmt, ...), warn_at(Tok *t, const char *fmt, ...);
extern int nerrors, no_warnings, strict;
struct buf { unsigned char *p; int n, cap; };
void put(struct buf *b, const void *p, int n);
char *read_file(const char *path, int *size); // NULL if it cannot; a zero byte follows

// ---- pp.c
enum { T_EOF, T_NAME, T_NUM, T_STR, T_CHAR, T_PUNCT, T_OTHER };
struct name { // every identifier exists once
    char *s;
    int len, keyword;
    struct macro *macro;
    Sym *sym, *tag; // what it means right now
    Name *link;
};
struct tok {
    int kind, op, len, line; // op: the punctuation or keyword
    char bol, space;         // first on its line; after a space
    const char *s, *file;
    const char *text;  // the file's whole text, to show the line in messages
    Name *name;
    Tok *at;           // the token to blame in messages: where a macro was used
    struct hide *hide; // macros not to expand again
    Tok *next;
};
// Punctuation of one character is that character.
enum { P_ARROW = 256, P_INC, P_DEC, P_SHL, P_SHR, P_LE, P_GE, P_EQ, P_NE, P_LAND, P_LOR, P_DOTS, P_MULEQ, P_DIVEQ, P_MODEQ, P_ADDEQ, P_SUBEQ,
    P_SHLEQ, P_SHREQ, P_ANDEQ, P_XOREQ, P_OREQ, P_PASTE,
    K_AUTO = 300, K_BREAK, K_CASE, K_CHAR, K_CONST, K_CONTINUE, K_DEFAULT, K_DO, K_DOUBLE, K_ELSE, K_ENUM, K_EXTERN, K_FLOAT, K_FOR, K_GOTO, K_IF,
    K_INT, K_LONG, K_REGISTER, K_RETURN, K_SHORT, K_SIGNED, K_SIZEOF, K_STATIC, K_STRUCT, K_SWITCH, K_TYPEDEF, K_UNION, K_UNSIGNED, K_VOID,
    K_VOLATILE, K_WHILE };
Name *intern(const char *s, int n);
void pp_init(void), pp_reset(void), pp_include_dir(const char *dir), pp_define(const char *text), pp_undef(const char *name);
Tok *preprocess(const char *path);
void print_tokens(Tok *t, FILE *f);
int read_char(const char **p, const char *end, Tok *t); // one character of a literal

// ---- type.c
enum { VOID, CHAR, SCHAR, UCHAR, SHORT, USHORT, INT, UINT, LONG, ULONG, FLOAT, DOUBLE, LDOUBLE, PTR, ARRAY, FUNC, RECORD };
enum { CONST = 1, VOLATILE = 2 };
struct member { Name *name; Type *type; int off, pos, width; struct member *next; }; // width: 0 for all but bit-fields
struct record { Name *tag; int is_union, complete, size, align; struct member *members; };
struct param { Type *type; Name *name; Tok *tok; struct param *next; };
struct type {
    int kind, cv;
    int n;               // elements of an array, -1: not known
    Type *base;          // pointer to, array of, function returning
    struct record *rec;
    struct param *params;
    int dots, old;       // f(int, ...); f() says nothing about its parameters
};
extern Type *t_void, *t_char, *t_int, *t_uint, *t_long, *t_ulong, *t_double, *t_float, *t_wchar;
Type *basic(int kind), *pointer_to(Type *t), *array_of(Type *t, int n), *function(Type *ret), *qualified(Type *t, int cv), *promoted(Type *t);
Type *arithmetic(Type *a, Type *b), *composite(Type *a, Type *b);
int size_of(Type *t), align_of(Type *t), compatible(Type *a, Type *b);
int is_int(Type *t), is_float(Type *t), is_arith(Type *t), is_scalar(Type *t), is_unsigned(Type *t), is_complete(Type *t);
char *type_name(Type *t);
struct member *find_member(Type *t, Name *name);

// ---- symbols
enum { S_TYPEDEF, S_CONST, S_LOCAL, S_GLOBAL, S_ALIAS }; // S_ALIAS: a global, declared inside a function
enum { SEC_NONE, SEC_TEXT, SEC_RODATA, SEC_DATA, SEC_BSS };
struct sym {
    int kind, scope;
    Name *name;
    Type *type;
    Tok *tok;
    int value;                  // of an enumeration constant
    int is_static, inner, defined, used; // inner: static, inside a function
    int is_param, addressed, weight, reg, off; // locals: weight counts uses, more in loops
    int section, pos, index;    // globals: where it is; its place in the symbol table
    Sym *value_of;              // of an S_ALIAS
    Sym *outer, *next;          // the same name further out; the next one in its list
};
extern Sym *globals;
struct reloc { int section, pos, pc; Sym *sym; struct reloc *next; };
extern struct reloc *relocs;
extern struct buf sections[5]; // of the object being made; SEC_BSS has only a length
void add_reloc(int section, int pos, Sym *sym, int pc);
int place(int section, int size, int align); // makes room and returns where

// ---- trees
enum { N_NUM, N_FNUM, N_VAR, N_DEREF, N_ADDR, N_ADD, N_SUB, N_MUL, N_DIV, N_MOD, N_SHL, N_SHR, N_AND, N_OR, N_XOR, N_EQ, N_NE, N_LT, N_LE,
    N_LAND, N_LOR, N_NOT, N_NEG, N_COM, N_CAST, N_ASSIGN, N_ASSIGNOP, N_POSTINC, N_COND, N_COMMA, N_CALL,
    N_EXPR, N_BLOCK, N_IF, N_LOOP, N_RETURN, N_GOTO, N_LABEL, N_SWITCH, N_ZERO };
struct node {
    int op, val;        // val: number, label, operator of an assignment, or step
    int pos, width;     // N_DEREF of a bit-field
    int label, label2;  // N_LOOP: where continue goes; N_SWITCH: the default
    double fval;
    Type *type;
    Node *a, *b, *c, *next; // next: in lists of statements and arguments
    Sym *sym;
    struct cases { int value, label; struct cases *next; } *cases;
    Tok *tok;
};
// ---- expr.c
extern Tok *tok; // the next one
extern int loop_weight;
int accept(int op);
void expect(int op), syntax(const char *fmt, ...);
Node *new_node(int op, Type *type, Node *a, Node *b), *number(int v, Type *type), *var(Sym *s, Tok *t), *cast(Node *n, Type *t);
Node *expression(void), *assignment(void), *condition(void), *convert(Node *n, Type *t, Tok *at, const char *what), *assign(Node *a, Node *b, Tok *t);
Node *binary(int op, Node *a, Node *b, Tok *t), *deref(Node *p, Tok *t), *address(Node *n, Tok *t), *decay(Node *n), *member(Node *s, struct member *m, Tok *t);
int constant(const char *what);
int constant_address(Node *n, Sym **sym, int *off); // is it a constant address, or a number (sym: NULL)?
char *read_string(int *n, Type **element); // n: how many elements, with the zero at the end
int lookup_type(Tok *t); // is it the name of a type?

// ---- parse.c
int starts_type(void), new_label(void);
Type *type_in_parentheses(void);
extern int file_number;
Sym *declare_helper(const char *name); // a function of the library that generated code calls
Sym *new_local(Type *t), *new_static(Type *t, int section), *declare_implicit(Name *n, Tok *t);
void parse(Tok *t);

// ---- gen.c, obj.c, link.c
void gen_function(Sym *f, Node *body, Sym *locals, int nlabels);
void obj_write(struct buf *out, const char *name);
void obj_reset(void);
void link_object(char *data, int size, const char *name), link_archive(const char *path), link_program(const char *out);
