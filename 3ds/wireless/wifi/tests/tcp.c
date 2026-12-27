// SPDX-License-Identifier: GPL-3.0-only
// Real IPv4 and TCP over a local libslirp Ethernet link. No adapter or root needed.
#include "d3_tcp.h"
#include "netif.h"
#include "ap.h"
#include <arpa/inet.h>
#include <assert.h>
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <slirp/libslirp.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <sys/wait.h>
#include <unistd.h>

static Slirp *peer;
static struct pollfd fds[32];
static int used;
static uint32_t epoch;
static unsigned inbound, outbound;
static struct { uint8_t data[1514]; size_t len; } queue[64];
static bool unplugged, drop_first_syn = true;
static unsigned syns, queries, ignored_dns;
static uint8_t dropped_sequence[4];
static bool dropped_data, recovered_data;

static int64_t nanoseconds(void *unused)
{
    (void)unused;
    struct timespec t;
    assert(!clock_gettime(CLOCK_MONOTONIC, &t));
    return t.tv_sec * INT64_C(1000000000) + t.tv_nsec;
}

uint32_t wifi_net_millis(void) { return nanoseconds(NULL)/1000000 - epoch; }

static int add_fd(int fd, int events, void *unused)
{
    (void)unused;
    assert(used < 32);
    fds[used] = (struct pollfd){.fd=fd, .events=
        ((events & SLIRP_POLL_IN) ? POLLIN : 0) | ((events & SLIRP_POLL_OUT) ? POLLOUT : 0) |
        ((events & SLIRP_POLL_PRI) ? POLLPRI : 0)};
    return used++;
}

static int ready(int index, void *unused)
{
    (void)unused;
    int e = fds[index].revents;
    return ((e & POLLIN) ? SLIRP_POLL_IN : 0) | ((e & POLLOUT) ? SLIRP_POLL_OUT : 0) |
        ((e & POLLPRI) ? SLIRP_POLL_PRI : 0) | ((e & POLLERR) ? SLIRP_POLL_ERR : 0) |
        ((e & POLLHUP) ? SLIRP_POLL_HUP : 0);
}

static void ignore_fd(int fd, void *p) { (void)fd; (void)p; }
static void notify(void *p) { (void)p; }

static ssize_t packet(const void *buf, size_t len, void *unused)
{
    (void)unused;
    assert(len <= 1514 && inbound-outbound < 64);
    memcpy(queue[inbound%64].data, buf, len);
    queue[inbound++%64].len = len;
    return len;
}

static int from_peer(uint8_t *buf, size_t max)
{
    if (unplugged) return -1;
    if (inbound == outbound) {
        used = 0;
        uint32_t ms = 1;
        slirp_pollfds_fill(peer, &ms, add_fd, NULL);
        assert(poll(fds, used, ms) >= 0);
        slirp_pollfds_poll(peer, 0, ready, NULL);
    }
    if (inbound == outbound) return 0;
    size_t len = queue[outbound%64].len;
    assert(len <= max);
    memcpy(buf, queue[outbound++%64].data, len);
    return (int)len;
}

static void put16(uint8_t *p, unsigned n) { p[0] = n>>8; p[1] = n; }

// Answer only the local test names. Never forward DNS.
static void dns_reply(const uint8_t *q, size_t n)
{
    static const uint8_t name[] = {4,'e','c','h','o',4,'t','e','s','t',0,0,1,0,1};
    static const uint8_t a[] = {0xc0,12,0,1,0,1,0,0,0,10,0,4,10,0,2,2};
    assert(n>=54+sizeof(name));
    bool missing=!memcmp(q+54,"\004gone",5);
    bool many=!memcmp(q+54,"\004many",5), duplicate=!memcmp(q+54,"\004dual",5);
    assert(missing || many || duplicate || !memcmp(q+54,name,sizeof(name)));
    unsigned answers=missing ? 0 : many ? 9 : duplicate ? 3 : 1;
    uint8_t r[54+sizeof(name)+9*sizeof(a)];
    memcpy(r,q,54+sizeof(name));
    unsigned length=54+sizeof(name);
    for (unsigned i=0;i<answers;++i) {
        memcpy(r+length,a,sizeof(a));
        length+=sizeof(a);
        r[length-1]+=duplicate ? i/2 : i;
    }
    memcpy(r,q+6,6); memcpy(r+6,q,6);
    memcpy(r+26,q+30,4); memcpy(r+30,q+26,4);
    memcpy(r+34,q+36,2); memcpy(r+36,q+34,2);
    put16(r+38,length-34); put16(r+40,0);
    put16(r+44,missing ? 0x8183 : 0x8180); put16(r+48,answers); put16(r+50,0); put16(r+52,0);
    put16(r+16,length-14); put16(r+24,0);
    unsigned sum = 0;
    for (int i=14; i<34; i+=2) sum += (r[i]<<8) + r[i+1];
    while (sum>>16) sum = (sum&65535)+(sum>>16);
    put16(r+24,~sum);
    packet(r,length,NULL);
    ++queries;
}

// Reflect the UDP fixture locally, including empty and full-size datagrams.
// Swapping both endpoint pairs preserves the IP and UDP checksums.
static void udp_echo(const uint8_t *q,size_t n)
{
    uint8_t r[1514];
    assert(n>=42 && n<=sizeof(r) && q[14]==0x45);
    assert(!memcmp(q+30,(uint8_t[]){10,0,2,2},4));
    assert(n==34u+(q[38]<<8)+q[39] && (q[40] || q[41]));
    unsigned sum=17+n-34;
    for (size_t i=26;i<n;i+=2) sum+=(q[i]<<8)+(i+1<n ? q[i+1] : 0);
    while (sum>>16) sum=(sum&65535)+(sum>>16);
    assert(sum==65535);
    memcpy(r,q,n);
    memcpy(r,q+6,6); memcpy(r+6,q,6);
    memcpy(r+26,q+30,4); memcpy(r+30,q+26,4);
    memcpy(r+34,q+36,2); memcpy(r+36,q+34,2);
    // A single request can release two complete batches into the link.
    int copies=n==47 && !memcmp(q+42,"burst",5) ? 8 : 1;
    for (int i=0;i<copies;++i) packet(r,n,NULL);
}

static int to_peer(const uint8_t *buf, size_t n)
{
    if (unplugged) return -1;
    if (n>=42 && buf[12]==8 && !buf[13] && buf[23]==17 &&
        ((buf[36]<<8)+buf[37])==3737) {
        udp_echo(buf,n);
        return n;
    }
    if (n >= 54 && buf[12]==8 && !buf[13]) {
        if (buf[23]==17 && !buf[36] && buf[37]==53) {
            if (n>=60 && !memcmp(buf+54,"\004drop",5)) {
                ++ignored_dns;
                return n;
            }
            dns_reply(buf,n);
            return n;
        }
        if (buf[23]==6) {
            assert(!memcmp(buf+30,(uint8_t[]){10,0,2,2},4));
            if (buf[47]&2) {
                ++syns;
                if (drop_first_syn) { drop_first_syn = false; return n; }
            } else if (n>=256) {
                // Drop an entire data segment, then observe its retransmission.
                if (!dropped_data) {
                    memcpy(dropped_sequence,buf+38,4);
                    dropped_data=true;
                    return n;
                }
                if (!memcmp(dropped_sequence,buf+38,4)) recovered_data=true;
            }
        }
    }
    slirp_input(peer,buf,(int)n);
    return n;
}

#include "client.h"

static void *echo(void *arg)
{
    int listener = *(int *)arg;
    int fd = accept(listener,NULL,NULL);
    assert(fd >= 0);
    char request[sizeof(get)-1];
    assert(recv(fd,request,sizeof(request),MSG_WAITALL)==sizeof(request));
    assert(!memcmp(request,get,sizeof(request)));
    assert(send(fd,page,sizeof(page)-1,0)==sizeof(page)-1 && !shutdown(fd,SHUT_WR));
    close(fd);
    fd = accept(listener,NULL,NULL);
    assert(fd >= 0);
    size_t total = 0;
    while (total < PAYLOAD) {
        uint8_t buf[703];
        ssize_t n = recv(fd,buf,sizeof(buf),0);
        assert(n > 0);
        for (ssize_t sent = 0; sent<n;) {
            ssize_t k = send(fd,buf+sent,n-sent,0);
            assert(k > 0);
            sent += k;
        }
        total += n;
    }
    assert(total == PAYLOAD && !shutdown(fd,SHUT_WR));
    close(fd);
    int held=accept(listener,NULL,NULL);
    uint8_t byte;
    assert(held>=0 && recv(held,&byte,1,0)==1 && byte=='a');
    assert(recv(held,&byte,1,0)==0);
    fd=accept(listener,NULL,NULL);
    assert(fd>=0 && send(fd,"b",1,0)==1);
    close(fd);
    close(held);
    for (unsigned i=0;i<4;++i) {
        uint8_t b;
        fd=accept(listener,NULL,NULL);
        assert(fd>=0 && recv(fd,&b,1,0)==1 && send(fd,&b,1,0)==1);
        assert(!shutdown(fd,SHUT_WR));
        close(fd);
    }
    return NULL;
}

int main(int argc, char **argv)
{
    alarm(18);
    assert((argc==2 || argc==3) && (argv[1][0]=='2' || argv[1][0]=='3'));
    int mode = argv[1][0]-'0';
    pid_t pid=0;
    int link[2]={-1,-1};
    if (argc==3) {
        assert(!socketpair(AF_UNIX,SOCK_SEQPACKET,0,link));
        pid=fork();
        assert(pid>=0);
        if (!pid) {
            close(link[0]);
            assert(dup2(link[1],3)==3);
            if (link[1]!=3) close(link[1]);
            execlp("qemu-arm","qemu-arm","-cpu","arm11mpcore",argv[2],NULL);
            _exit(127);
        }
        close(link[1]);
    }
    SlirpConfig cfg = {.version=4,.in_enabled=true};
    cfg.vnetwork.s_addr=inet_addr("10.0.2.0");
    cfg.vnetmask.s_addr=inet_addr("255.255.255.0");
    cfg.vhost.s_addr=inet_addr("10.0.2.2");
    cfg.vdhcp_start.s_addr=inet_addr("10.0.2.15");
    cfg.vnameserver.s_addr=inet_addr("10.0.2.3");
    SlirpCb cb = {.send_packet=packet, .clock_get_ns=nanoseconds, .register_poll_fd=ignore_fd,
                  .unregister_poll_fd=ignore_fd, .notify=notify};
    peer = slirp_new(&cfg,&cb,NULL);
    assert(peer);
    int listener = socket(AF_INET,SOCK_STREAM,0);
    struct sockaddr_in addr = {.sin_family=AF_INET,.sin_addr.s_addr=htonl(INADDR_LOOPBACK)};
    assert(listener>=0 && !bind(listener,(struct sockaddr *)&addr,sizeof(addr)) && !listen(listener,5));
    socklen_t alen=sizeof(addr);
    assert(!getsockname(listener,(struct sockaddr *)&addr,&alen));
    pthread_t thread;
    assert(!pthread_create(&thread,NULL,echo,&listener));
    if (pid) {
        uint16_t start[2]={mode,ntohs(addr.sin_port)};
        assert(write(link[0],start,sizeof(start))==sizeof(start));
        uint8_t buf[1514];
        for (;;) {
            int n=read(link[0],buf,sizeof(buf));
            if (!n) break;
            if (n==1) {
                n=from_peer(buf,sizeof(buf));
                assert(n>=0);
                if (!n) { buf[0]=0; n=1; }
                assert(write(link[0],buf,n)==n);
            } else {
                assert(n>=14 && to_peer(buf,n)==n);
            }
        }
        close(link[0]);
        int status;
        assert(waitpid(pid,&status,0)==pid && WIFEXITED(status) && !WEXITSTATUS(status));
    } else client_test(mode,ntohs(addr.sin_port));
    assert(queries>=2 && ignored_dns && syns>=2 && recovered_data);
    assert(!pthread_join(thread,NULL));
    close(listener);
    slirp_cleanup(peer);
    printf("DHCP, DNS timeout/retry, ARP, SYN/data retry, clock wrap, %u echo bytes, 4 sockets, EOF and link loss passed\n",PAYLOAD);
}
