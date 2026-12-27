// Open files: what a program's descriptors point at. A file is a node of the
// filesystem, one end of a pipe, or a terminal.
#include "os.h"

struct pipe { u8 buf[4096]; u32 r, w; int readers, writers; };

static struct file *file_new(int type, int flags) {
    struct file *f = kmalloc(sizeof *f);
    f->type = type;
    f->flags = flags;
    f->refs = 1;
    return f;
}
struct file *file_node(struct node *n, int flags) {
    struct file *f = file_new(F_NODE, flags);
    f->node = fs_ref(n);
    if (n->gen) f->text = fs_read(n, &f->size); // one consistent snapshot
    return f;
}
struct file *file_tty(struct term *t) {
    struct file *f = file_new(F_TTY, OPEN_READ | OPEN_WRITE);
    f->term = term_ref(t);
    return f;
}
struct file *file_sock(struct sock *s) {
    struct file *f = file_new(F_SOCK, OPEN_READ | OPEN_WRITE);
    f->sock = s;
    return f;
}
struct file *file_audio(int pid) {
    struct file *f = file_new(F_AUDIO, OPEN_WRITE);
    f->voice = audio_open(pid);
    return f;
}
void file_pipe(struct file *ends[2]) {
    struct pipe *p = kmalloc(sizeof *p);
    p->readers = p->writers = 1;
    ends[0] = file_new(F_PIPE, OPEN_READ);
    ends[1] = file_new(F_PIPE, OPEN_WRITE);
    ends[0]->pipe = ends[1]->pipe = p;
}
struct file *file_ref(struct file *f) {
    f->refs++;
    return f;
}
void file_close(struct file *f) {
    if (!f || --f->refs) return;
    if (f->type == F_NODE) fs_unref(f->node);
    else if (f->type == F_TTY) term_unref(f->term);
    else if (f->type == F_SOCK) sock_close(f->sock);
    else if (f->type == F_AUDIO) audio_close(f->voice);
    else {
        struct pipe *p = f->pipe;
        if (f->flags & OPEN_WRITE) p->writers--;
        else p->readers--;
        wakeup(p);
        if (!p->readers && !p->writers) kfree(p);
    }
    kfree(f->text);
    kfree(f);
}

static int pipe_read(struct pipe *p, u8 *b, u32 n) {
    while (p->r == p->w) {
        if (!p->writers) return 0;
        if (!wait_on(p)) return -E_RESTART;
    }
    u32 k = 0;
    for (; k < n && p->r != p->w; k++) b[k] = p->buf[p->r++ % sizeof p->buf];
    wakeup(p);
    return k;
}
static int pipe_write(struct pipe *p, const u8 *b, u32 n) {
    u32 k = 0;
    while (k < n) {
        if (!p->readers) {
            if (current->proc) proc_signal(current->proc, SIG_PIPE);
            return -E_PIPE;
        }
        // Up to a full buffer goes in one piece, so lines do not get mixed up.
        u32 room = sizeof p->buf - (p->w - p->r);
        if (!room || (n <= sizeof p->buf && room < n)) {
            if (!wait_on(p)) return k ? (int)k : -E_RESTART;
            continue;
        }
        for (; k < n && p->w - p->r < sizeof p->buf; k++) p->buf[p->w++ % sizeof p->buf] = b[k];
        wakeup(p);
    }
    return n;
}
int file_read(struct file *f, void *b, u32 n) {
    if (!(f->flags & OPEN_READ)) return -E_BADF;
    if (!n) return 0;
    if (f->type == F_PIPE) return pipe_read(f->pipe, b, n);
    if (f->type == F_TTY) return term_read(f->term, b, n);
    if (f->type == F_SOCK) return sock_receive(f->sock, b, n, NULL);
    if (f->node->dir) return -E_ISDIR;
    u32 size = f->text ? f->size : f->node->size;
    if (f->off >= size) return 0;
    if (!f->text && !fs_load(f->node)) return -E_IO;
    n = MIN(n, size - f->off);
    memcpy(b, (f->text ? (u8 *)f->text : f->node->data) + f->off, n);
    f->off += n;
    return n;
}
int file_write(struct file *f, const void *b, u32 n) {
    if (!(f->flags & OPEN_WRITE)) return -E_BADF;
    if (!n) return 0;
    if (f->type == F_PIPE) return pipe_write(f->pipe, b, n);
    if (f->type == F_SOCK) return sock_send(f->sock, b, n, NULL);
    if (f->type == F_AUDIO) return audio_write(f->voice, b, n);
    if (f->type == F_TTY) {
        if (!f->term->win) return -E_IO;
        term_write(f->term, b, n);
        return n;
    }
    if (f->node->null) return n;
    if (f->flags & OPEN_APPEND) f->off = f->node->size;
    if (!fs_write_at(f->node, f->off, b, n)) return f->node->gen ? -E_ROFS : -E_NOSPC;
    f->off += n;
    return n;
}
int file_seek(struct file *f, int off, int whence) {
    if (f->type != F_NODE) return -E_SPIPE;
    u32 size = f->text ? f->size : f->node->size, base = whence == 0 ? 0 : whence == 1 ? f->off : size;
    if (whence < 0 || whence > 2 || (off < 0 && (u32)-off > base) || base + off > 0x7fffffff) return -E_INVAL;
    return f->off = base + off;
}
