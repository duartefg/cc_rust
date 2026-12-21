// expect-error: `in` does not live long enough
// expect-error: `config` does not live long enough
// expect-error: `flag` does not live long enough
// expect-error: `config` does not live long enough
// expect-error: `o` does not live long enough
// Results of functions the checker knows nothing about that may still keep the address of a
// local, going by types
#include <stddef.h>
#include <stdint.h>

struct sockaddr_x { uint16_t family; char data[14]; };
struct sockaddr_in_x { uint16_t family; uint16_t port; uint32_t addr; char zero[8]; };
struct Parser;
struct Config { int depth; };
struct Opts { int count; int *flag; };
struct Doc { struct Node *root; };
struct Node { struct Config *config; struct Node *next; };

struct sockaddr_x *as_generic(struct sockaddr_in_x *in);
struct Parser *new_parser(struct Config *config);
struct Opts *add_flag(struct Opts *o, int *flag);
struct Doc *parse(const char *text, struct Config *config);
void *buffer_of(struct Opts *o);

// A struct with the same start may be the local itself
struct sockaddr_x *generic(void) {
    struct sockaddr_in_x in = {0};
    return as_generic(&in);
}

// An opaque struct may hold anything
struct Parser *parser(void) {
    struct Config config = {1};
    return new_parser(&config);
}

// A member of the argument's type
struct Opts *opts(struct Opts *o) {
    int flag = 0;
    return add_flag(o, &flag);
}

// Reached through a pointer member
struct Doc *doc(const char *text) {
    struct Config config = {2};
    return parse(text, &config);
}

// A `void *` result may be the local itself
void *buffer(void) {
    struct Opts o = {0};
    return buffer_of(&o);
}
