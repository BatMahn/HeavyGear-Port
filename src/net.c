#include "net.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef int socklen_t;
#define CLOSESOCK closesocket
static void sock_nonblock(SOCKET s) { u_long one = 1; ioctlsocket(s, FIONBIO, &one); }
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
typedef int SOCKET;
#define INVALID_SOCKET (-1)
#define CLOSESOCK close
static void sock_nonblock(SOCKET s) { fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK); }
#endif

enum { T_JOIN = 1, T_WELCOME, T_ROSTER, T_DATA, T_RDATA, T_ACK, T_BYE };
#define HDR 15        /* "HGN1", type, from u16, to u16, seq u32, size u16 */
#define RESEND_MS 200
#define MAXQ 512      /* reliable messages in flight */
#define RECV_WINDOW 512
#define INQ 256       /* messages waiting for net_recv */

typedef struct {
    int  used, id, slot;
    char name[17];
    struct sockaddr_in addr;
    unsigned seq_out;                 /* next reliable sequence to this peer */
    unsigned seq_in;                  /* last contiguous reliable sequence delivered */
    unsigned received[RECV_WINDOW];   /* sequences delivered ahead of seq_in */
} peer;

typedef struct { int used, to; unsigned seq, last; int len; unsigned char d[HDR + NET_MAX_MSG]; } pending;
typedef struct { int from, len; unsigned char d[NET_MAX_MSG]; } inmsg;

struct net {
    SOCKET s;
    int host, me, started, next_id, removed;
    int round_number;
    peer p[NET_MAX_PLAYERS + 1];      /* the host's: the joiners (p[0] unused); a joiner's: p[0] the host */
    net_player roster[NET_MAX_PLAYERS];
    int nroster;
    net_player round[NET_MAX_PLAYERS];
    int nround;
    pending q[MAXQ];
    inmsg in[INQ];
    int in_head, in_n;
    unsigned join_sent;
    unsigned roster_seq;
    int roster_dirty;
    char name[17];
    char sname[33];                   /* the session's (game's) name, the host's */
    int  max;                         /* the most players the host takes */
};

unsigned net_ms(void)
{
#ifdef _WIN32
    return (unsigned)GetTickCount();
#else
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (unsigned)(t.tv_sec * 1000u + t.tv_nsec / 1000000u);
#endif
}

static void put16(unsigned char *p, unsigned v) { p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8); }
static void put32(unsigned char *p, unsigned v) { put16(p, v & 0xffff); put16(p + 2, v >> 16); }
static unsigned get16(const unsigned char *p) { return (unsigned)p[0] | (unsigned)p[1] << 8; }
static unsigned get32(const unsigned char *p) { return get16(p) | get16(p + 2) << 16; }

static SOCKET sock_open(int port, char *err, int errlen)
{
#ifdef _WIN32
    static int wsa;
    if (!wsa) { WSADATA d; if (WSAStartup(MAKEWORD(2, 2), &d)) { snprintf(err, errlen, "WSAStartup"); return INVALID_SOCKET; } wsa = 1; }
#endif
    SOCKET s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s == INVALID_SOCKET) { snprintf(err, errlen, "socket"); return INVALID_SOCKET; }
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    a.sin_port = htons((unsigned short)port);
    if (bind(s, (struct sockaddr *)&a, sizeof a) < 0) { snprintf(err, errlen, "bind port %d", port); CLOSESOCK(s); return INVALID_SOCKET; }
    sock_nonblock(s);
    return s;
}

static void raw_send(net *n, const struct sockaddr_in *to, const unsigned char *d, int len)
{
    sendto(n->s, (const char *)d, len, 0, (const struct sockaddr *)to, sizeof *to);
}

static peer *peer_by_id(net *n, int id)
{
    for (int i = 0; i <= NET_MAX_PLAYERS; i++) if (n->p[i].used && n->p[i].id == id) return &n->p[i];
    return NULL;
}

static peer *peer_by_addr(net *n, const struct sockaddr_in *a)
{
    for (int i = 0; i <= NET_MAX_PLAYERS; i++)
        if (n->p[i].used && n->p[i].addr.sin_addr.s_addr == a->sin_addr.s_addr && n->p[i].addr.sin_port == a->sin_port)
            return &n->p[i];
    return NULL;
}

static int frame(unsigned char *d, int type, int from, int to, unsigned seq, const void *buf, int len)
{
    memcpy(d, "HGN1", 4);
    d[4] = (unsigned char)type;
    put16(d + 5, (unsigned)from);
    put16(d + 7, (unsigned)to);
    put32(d + 9, seq);
    put16(d + 13, (unsigned)len);
    if (len) memcpy(d + HDR, buf, (size_t)len);
    return HDR + len;
}

static unsigned next_sequence(unsigned seq)
{
    return seq == 0xffffffffu ? 1 : seq + 1;
}

/* Reserve enough room for a broadcast across all its links before accepting it. */
static int route_ready(const net *n, peer *const *links, int count)
{
    if (!count) return 1;
    int rooms = MAXQ;
    for (int i = 0; i < MAXQ; i++) {
        const pending *q = &n->q[i];
        if (!q->used) continue;
        rooms--;
        for (int k = 0; k < count; k++)
            if (q->to == links[k]->id && links[k]->seq_out - q->seq >= RECV_WINDOW - 1) return 0;
    }
    return rooms >= count;
}

/* A message over one link. The route has reserved space for reliable messages. */
static void link_send(net *n, peer *pr, int type, int from, int to, int reliable, const void *buf, int len)
{
    unsigned char d[HDR + NET_MAX_MSG];
    unsigned seq = reliable ? next_sequence(pr->seq_out) : 0;
    int l = frame(d, reliable && type == T_DATA ? T_RDATA : type, from, to, seq, buf, len);
    if (reliable) {
        pr->seq_out = seq;
        for (int i = 0; i < MAXQ; i++) {
            if (n->q[i].used) continue;
            n->q[i].used = 1;
            n->q[i].to = pr->id;
            n->q[i].seq = seq;
            n->q[i].last = net_ms();
            n->q[i].len = l;
            memcpy(n->q[i].d, d, (size_t)l);
            break;
        }
    }
    raw_send(n, &pr->addr, d, l);
}

static int route_links(net *n, int from, int to, peer *out[NET_MAX_PLAYERS])
{
    int used = 0;
    if (!n->host) {
        if (n->p[0].used) out[used++] = &n->p[0];
        return used;
    }
    for (int i = 1; i <= NET_MAX_PLAYERS; i++)
        if (n->p[i].used && n->p[i].id != from && (!to || n->p[i].id == to)) out[used++] = &n->p[i];
    return used;
}

static int route_data(net *n, int from, int to, int reliable, const void *buf, int len)
{
    peer *links[NET_MAX_PLAYERS];
    int count = route_links(n, from, to, links);
    if (reliable && !route_ready(n, links, count)) return -1;
    for (int i = 0; i < count; i++) link_send(n, links[i], T_DATA, from, to, reliable, buf, len);
    return 0;
}

static void deliver(net *n, int from, const unsigned char *buf, int len)
{
    if (n->in_n >= INQ || len > NET_MAX_MSG) return;
    inmsg *m = &n->in[(n->in_head + n->in_n) % INQ];
    m->from = from;
    m->len = len;
    memcpy(m->d, buf, (size_t)len);
    n->in_n++;
}

static void roster_build(net *n)
{
    n->nroster = 1;
    n->roster[0] = (net_player){.id = n->me, .slot = 0};
    snprintf(n->roster[0].name, sizeof n->roster[0].name, "%s", n->name);
    for (int i = 1; i <= NET_MAX_PLAYERS && n->nroster < NET_MAX_PLAYERS; i++) {
        const peer *p = &n->p[i];
        if (!p->used) continue;
        int at = n->nroster++;
        while (at > 0 && n->roster[at - 1].id > p->id) {
            n->roster[at] = n->roster[at - 1];
            at--;
        }
        n->roster[at] = (net_player){.id = p->id};
        memcpy(n->roster[at].name, p->name, sizeof n->roster[at].name);
    }
    for (int i = 0; i < n->nroster; i++) n->roster[i].slot = i;
}

static void roster_send(net *n)
{
    peer *links[NET_MAX_PLAYERS];
    int count = route_links(n, n->me, 0, links);
    n->roster_dirty = !route_ready(n, links, count);
    if (n->roster_dirty) return;
    unsigned char b[NET_MAX_MSG];
    int l = 2;
    const net_player *players = n->started ? n->round : n->roster;
    const int size = n->started ? n->nround : n->nroster;
    b[0] = (unsigned char)size;
    /* The low bit is the legacy started flag. Series use the remaining bits for the round. */
    b[1] = (unsigned char)(n->round_number * 2 + n->started);
    for (int i = 0; i < size; i++) {
        put16(b + l, (unsigned)players[i].id);
        memcpy(b + l + 2, players[i].name, 16);
        l += 18;
    }
    for (int i = 0; i < count; i++) link_send(n, links[i], T_ROSTER, n->me, links[i]->id, 1, b, l);
}

static net *net_new(int port, const char *name, char *err, int errlen)
{
    SOCKET s = sock_open(port, err, errlen);
    if (s == INVALID_SOCKET) return NULL;
    net *n = calloc(1, sizeof *n);
    if (!n) { CLOSESOCK(s); snprintf(err, errlen, "could not allocate the game session"); return NULL; }
    n->s = s;
    snprintf(n->name, sizeof n->name, "%s", name && name[0] ? name : "Player");
    return n;
}

net *net_host(int port, const char *name, char *err, int errlen)
{
    net *n = net_new(port ? port : NET_DEFAULT_PORT, name, err, errlen);
    if (!n) return NULL;
    n->host = 1;
    n->me = 1;
    n->next_id = 2;
    roster_build(n);
    return n;
}

net *net_join(const char *host, int port, const char *name, char *err, int errlen)
{
    net *n = net_new(0, name, err, errlen);
    if (!n) return NULL;
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    char ps[16];
    snprintf(ps, sizeof ps, "%d", port ? port : NET_DEFAULT_PORT);
    if (getaddrinfo(host, ps, &hints, &res) || !res) { snprintf(err, errlen, "unknown host %s", host); net_close(n); return NULL; }
    memcpy(&n->p[0].addr, res->ai_addr, sizeof n->p[0].addr);
    freeaddrinfo(res);
    n->p[0].used = 1;
    n->p[0].id = 1;
    snprintf(n->p[0].name, sizeof n->p[0].name, "host");
    return n;
}

void net_close(net *n)
{
    if (!n) return;
    unsigned char d[HDR];
    for (int i = 0; i <= NET_MAX_PLAYERS; i++)
        if (n->p[i].used) { int l = frame(d, T_BYE, n->me, n->p[i].id, 0, NULL, 0); raw_send(n, &n->p[i].addr, d, l); }
    CLOSESOCK(n->s);
    free(n);
}

/* 1 already delivered, 0 within the receive window, -1 temporarily too far ahead. */
static int received(const peer *pr, unsigned seq)
{
    unsigned distance = seq - pr->seq_in;
    if (!distance || distance >= 0x80000000u || pr->received[seq % RECV_WINDOW] == seq) return 1;
    /* Sequence zero is reserved by the wire format. Leave the same window space at wrap. */
    return distance <= RECV_WINDOW ? 0 : -1;
}

static void mark_received(peer *pr, unsigned seq)
{
    pr->received[seq % RECV_WINDOW] = seq;
    unsigned next = next_sequence(pr->seq_in);
    while (pr->received[next % RECV_WINDOW] == next) {
        pr->received[next % RECV_WINDOW] = 0;
        pr->seq_in = next;
        next = next_sequence(next);
    }
}

static void ack(net *n, const peer *pr, unsigned seq)
{
    unsigned char b[HDR];
    int len = frame(b, T_ACK, n->me, pr->id, seq, NULL, 0);
    raw_send(n, &pr->addr, b, len);
}

static void drop_peer(net *n, peer *pr)
{
    int id = pr->id;
    memset(pr, 0, sizeof *pr);
    for (int i = 0; i < MAXQ; i++) if (n->q[i].used && n->q[i].to == id) n->q[i].used = 0;
    if (n->host) {
        roster_build(n);
        if (!n->started) roster_send(n);
    }
}

int net_remove_player(net *n, int id)
{
    if (!n || !n->host || n->started || id == n->me) return -1;
    peer *p = peer_by_id(n, id);
    if (!p) return -1;
    unsigned char datagram[HDR + 1];
    int size = frame(datagram, T_BYE, n->me, id, 0, "K", 1);
    for (int i = 0; i < 3; i++) raw_send(n, &p->addr, datagram, size);
    drop_peer(n, p);
    return 0;
}

void net_poll(net *n)
{
    unsigned char d[HDR + NET_MAX_MSG + 64];
    struct sockaddr_in a;
    for (;;) {
        socklen_t al = sizeof a;
        int l = (int)recvfrom(n->s, (char *)d, sizeof d, 0, (struct sockaddr *)&a, &al);
        if (l >= 4 && !memcmp(d, "HGQ1", 4)) {   /* a lobby looking for sessions (net_find) */
            if (n->host && !n->started) {
                unsigned char r[48];
                memset(r, 0, sizeof r);
                memcpy(r, "HGR1", 4);
                r[4] = (unsigned char)n->nroster;
                r[5] = (unsigned char)(n->max ? n->max : NET_MAX_PLAYERS);
                snprintf((char *)r + 6, 33, "%s", net_session_name(n));
                sendto(n->s, (const char *)r, 6 + 33, 0, (const struct sockaddr *)&a, sizeof a);
            }
            continue;
        }
        if (l < HDR || memcmp(d, "HGN1", 4)) { if (l < 0) break; continue; }
        int type = d[4], from = (int)get16(d + 5), to = (int)get16(d + 7), len = (int)get16(d + 13);
        unsigned seq = get32(d + 9);
        if (len > l - HDR || len > NET_MAX_MSG) continue;
        const unsigned char *pl = d + HDR;
        peer *pr = peer_by_addr(n, &a);
        if (type == T_JOIN) {
            if (!n->host) continue;
            if (!pr) {
                if (n->started || n->nroster >= (n->max ? n->max : NET_MAX_PLAYERS)) continue;
                for (int i = 1; i <= NET_MAX_PLAYERS && !pr; i++)
                    if (!n->p[i].used) {
                        pr = &n->p[i];
                        memset(pr, 0, sizeof *pr);
                        pr->used = 1;
                        while (peer_by_id(n, n->next_id)) n->next_id = n->next_id == 65535 ? 2 : n->next_id + 1;
                        pr->id = n->next_id;
                        n->next_id = n->next_id == 65535 ? 2 : n->next_id + 1;
                        pr->addr = a;
                        snprintf(pr->name, sizeof pr->name, "%.*s", len < 16 ? len : 16, (const char *)pl);
                    }
                if (!pr) continue;
                roster_build(n);
            }
            unsigned char w[4];
            put16(w, (unsigned)pr->id);
            int fl = frame(d, T_WELCOME, n->me, pr->id, 0, w, 2);
            raw_send(n, &a, d, fl);
            roster_send(n);
            continue;
        }
        if (!pr) continue;
        if (type == T_ACK) {
            for (int i = 0; i < MAXQ; i++)
                if (n->q[i].used && n->q[i].to == pr->id && n->q[i].seq == seq) n->q[i].used = 0;
            continue;
        }
        if (type == T_BYE) {
            if (n->host) drop_peer(n, pr);
            else {
                n->started = -1;
                n->removed = len == 1 && pl[0] == 'K';
            }
            continue;
        }
        if (seq) {
            int status = received(pr, seq);
            if (status > 0) ack(n, pr, seq);
            if (status) continue;
        }
        if (type == T_DATA || type == T_RDATA) {
            int local = !n->host || !to || to == n->me;
            if (seq && local && n->in_n >= INQ) continue;
            if (n->host) {
                from = pr->id;
                if (to != n->me && route_data(n, from, to, seq != 0, pl, len)) continue;
            }
            if (local) deliver(n, from, pl, len);
        }
        /* A reliable data packet is acknowledged only after storage and relay have accepted it. */
        if (seq) {
            mark_received(pr, seq);
            ack(n, pr, seq);
        }
        if (type == T_WELCOME) {
            if (!n->host && len >= 2) n->me = (int)get16(pl);
            continue;
        }
        if (type == T_ROSTER) {
            if (n->host || len < 2 || !pl[0] || pl[0] > NET_MAX_PLAYERS ||
                len != 2 + pl[0] * 18 || n->started < 0 || !seq ||
                (n->roster_seq && (seq == n->roster_seq || seq - n->roster_seq >= 0x80000000u)))
                continue;
            int number = pl[1] >> 1;
            if (number > NET_MAX_ROUNDS || number < n->round_number ||
                (n->started && number == n->round_number)) continue;
            n->roster_seq = seq;
            n->round_number = number;
            n->nroster = 0;
            n->started = pl[1] & 1;
            for (int i = 0; i < pl[0]; i++) {
                net_player *q = &n->roster[n->nroster];
                q->id = (int)get16(pl + 2 + i * 18);
                memcpy(q->name, pl + 4 + i * 18, 16);
                q->name[16] = 0;
                q->slot = n->nroster++;
            }
            n->nround = n->started ? n->nroster : 0;
            if (n->nround) memcpy(n->round, n->roster, (size_t)n->nround * sizeof n->round[0]);
            continue;
        }
    }
    unsigned now = net_ms();
    if (n->host && n->roster_dirty) roster_send(n);
    if (!n->host && !n->me && now - n->join_sent > 300) {   /* knock until welcomed */
        int l = frame(d, T_JOIN, 0, 1, 0, n->name, (int)strlen(n->name));
        raw_send(n, &n->p[0].addr, d, l);
        n->join_sent = now;
    }
    for (int i = 0; i < MAXQ; i++)
        if (n->q[i].used && now - n->q[i].last >= RESEND_MS) {
            peer *pr = peer_by_id(n, n->q[i].to);
            if (!pr) { n->q[i].used = 0; continue; }
            raw_send(n, &pr->addr, n->q[i].d, n->q[i].len);
            n->q[i].last = now;
        }
}

int net_send(net *n, int to, int reliable, const void *buf, int len)
{
    if (!n || n->started < 0 || !n->me || len < 0 || len > NET_MAX_MSG || (len && !buf) ||
        (n->host && to && !peer_by_id(n, to))) return -1;
    return route_data(n, n->me, to, reliable, buf, len);
}

int net_recv(net *n, int *from, void *buf, int max)
{
    if (!n || !n->in_n) return -1;
    inmsg *m = &n->in[n->in_head];
    n->in_head = (n->in_head + 1) % INQ;
    n->in_n--;
    int l = m->len < max ? m->len : max;
    memcpy(buf, m->d, (size_t)l);
    if (from) *from = m->from;
    return l;
}

int net_me(const net *n) { return n ? n->me : 0; }
int net_is_host(const net *n) { return n && n->host; }

int net_players(const net *n, net_player *out)
{
    if (!n) return 0;
    if (out) memcpy(out, n->roster, sizeof(net_player) * (size_t)n->nroster);
    return n->nroster;
}

int net_round_players(const net *n, net_player *out)
{
    if (!n || !n->nround) return net_players(n, out);
    if (out) memcpy(out, n->round, sizeof(net_player) * (size_t)n->nround);
    return n->nround;
}

void net_start(net *n, int round_number)
{
    if (!n || !n->host || n->started) return;
    if (round_number != n->round_number && !(round_number == 1 && n->round_number == 0)) return;
    roster_build(n);
    n->nround = net_players(n, n->round);
    n->round_number = round_number;
    n->started = 1;
    roster_send(n);
}

int net_next_round(net *n)
{
    if (!n || !n->host || n->started != 1 || n->round_number < 1 || n->round_number >= NET_MAX_ROUNDS) return -1;
    n->round_number++;
    n->started = 0;
    n->nround = 0;
    roster_build(n);
    roster_send(n);
    return 0;
}

int net_round_number(const net *n) { return n ? n->round_number : 0; }

int net_started(const net *n) { return n && (n->me || n->started < 0) ? n->started : 0; }
int net_removed(const net *n) { return n && n->removed; }

void net_set_session(net *n, const char *name, int max)
{
    if (!n) return;
    snprintf(n->sname, sizeof n->sname, "%s", name ? name : "");
    n->max = max > 0 && max <= NET_MAX_PLAYERS ? max : 0;
}

const char *net_session_name(const net *n) { return n ? (n->sname[0] ? n->sname : n->name) : ""; }

/* ---- finding sessions on the LAN (the port's stand-in for dpEnumSessions) ---- */
struct net_find {
    SOCKET s;
    int port;
    unsigned last;
    net_session found[NET_MAX_SESSIONS];
    unsigned seen[NET_MAX_SESSIONS];
    int n;
};

net_find *net_find_open(int port)
{
    char err[64];
    SOCKET s = sock_open(0, err, sizeof err);
    if (s == INVALID_SOCKET) return NULL;
    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_BROADCAST, (const char *)&one, sizeof one);
    net_find *f = calloc(1, sizeof *f);
    if (!f) { CLOSESOCK(s); return NULL; }
    f->s = s;
    f->port = port ? port : NET_DEFAULT_PORT;
    return f;
}

void net_find_close(net_find *f)
{
    if (!f) return;
    CLOSESOCK(f->s);
    free(f);
}

void net_find_poll(net_find *f)
{
    if (!f) return;
    unsigned now = net_ms();
    if (!f->last || now - f->last >= NET_FIND_MS) {
        struct sockaddr_in a;
        memset(&a, 0, sizeof a);
        a.sin_family = AF_INET;
        a.sin_port = htons((unsigned short)f->port);
        a.sin_addr.s_addr = htonl(INADDR_BROADCAST);
        sendto(f->s, "HGQ1", 4, 0, (const struct sockaddr *)&a, sizeof a);
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);   /* a session on this machine */
        sendto(f->s, "HGQ1", 4, 0, (const struct sockaddr *)&a, sizeof a);
        f->last = now;
    }
    unsigned char d[64];
    struct sockaddr_in a;
    for (;;) {
        socklen_t al = sizeof a;
        int l = (int)recvfrom(f->s, (char *)d, sizeof d, 0, (struct sockaddr *)&a, &al);
        if (l < 0) break;
        if (l < 6 + 33 || memcmp(d, "HGR1", 4)) continue;
        char host[32];
        snprintf(host, sizeof host, "%s", inet_ntoa(a.sin_addr));
        int port = ntohs(a.sin_port), k;
        /* A local host can answer through the broadcast and through loopback. */
        int loopback = a.sin_addr.s_addr == htonl(INADDR_LOOPBACK);
        for (k = 0; k < f->n; k++) {
            const net_session *ss = &f->found[k];
            if (ss->port != port) continue;
            if (!strcmp(ss->host, host) || ((loopback || !strcmp(ss->host, "127.0.0.1")) &&
                                            !strncmp(ss->name, (const char *)d + 6, 32))) break;
        }
        if (k < f->n && loopback) snprintf(host, sizeof host, "%s", f->found[k].host);
        if (k == f->n) { if (f->n >= NET_MAX_SESSIONS) continue; f->n++; }
        net_session *ss = &f->found[k];
        snprintf(ss->host, sizeof ss->host, "%s", host);
        ss->port = port;
        ss->players = d[4];
        ss->max = d[5];
        memcpy(ss->name, d + 6, 32);
        ss->name[32] = 0;
        f->seen[k] = now;
    }
    for (int k = 0; k < f->n; k++)   /* a session silent for three rounds is gone */
        if (now - f->seen[k] > 3 * NET_FIND_MS) {
            f->found[k] = f->found[f->n - 1];
            f->seen[k] = f->seen[f->n - 1];
            f->n--;
            k--;
        }
}

int net_find_list(const net_find *f, net_session *out, int max)
{
    if (!f) return 0;
    int n = f->n < max ? f->n : max;
    if (out) memcpy(out, f->found, sizeof(net_session) * (size_t)n);
    return n;
}
