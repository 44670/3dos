// SPDX-License-Identifier: GPL-3.0-only
// Shared assertions for the host and ARM11 builds.
#pragma once
#include "d3_udp.h"
static unsigned reads, writes;
static uint32_t syn_address;
static uint16_t syn_port;
static uint16_t resolver_port;
static int tx_state;
static int32_t tx_ready(void) { return tx_state; }
static const uint8_t mac[6] = {2, 15, 18, 22, 10, 43};
int32_t wifi_net_read(uint8_t *buf, size_t max)
{
    uint8_t raw[1514];
    assert(max==sizeof(raw));
    assert(d3_net_poll(NULL,0,0)==D3_NET_BUSY); // Driver callbacks cannot reenter the stack.
    uint32_t ip;
    assert(d3_dns_resolve_ipv4("echo.test",&ip,1,10)==D3_TCP_BUSY);
    uint16_t port;
    assert(d3_tcp_getsockname(1,&ip,&port)==D3_TCP_BUSY);
    assert(d3_udp_open(0)==D3_NET_BUSY);
    ++reads;
    int n=from_peer(raw,max);
    return n>0 ? ap_downlink(raw,n,buf) : n;
}

int32_t wifi_net_write(const uint8_t *buf, size_t n)
{
    uint8_t raw[1514];
    // The tests bind one app socket to the client's observed DNS port.
    if (n>=54 && buf[12]==8 && !buf[13] && buf[23]==17 && !buf[36] && buf[37]==53)
        resolver_port=(buf[34]<<8)+buf[35];
    // Compare the local endpoint with the address and port on the outgoing SYN.
    if (n>=54 && buf[12]==8 && !buf[13] && buf[14]==0x45 && buf[23]==6 && (buf[47]&2)) {
        memcpy(&syn_address,buf+26,sizeof(syn_address));
        memcpy(&syn_port,buf+34,sizeof(syn_port));
    }
    ++writes;
    return to_peer(raw,ap_uplink(buf,n,raw));
}

#include "datagram.h"

enum { PAYLOAD = 32781 };
static const char get[]="GET / HTTP/1.0\r\nHost: echo.test\r\n\r\n";
static const char page[]="HTTP/1.0 200 OK\r\nContent-Length: 4\r\n\r\nKite";

// A simulated event loop starts before DHCP. One DNS server response is
// withheld and another name returns NXDOMAIN while the HTTP request runs.
static void event_loop(uint16_t port)
{
    _Static_assert(sizeof(d3_pollfd)==12 && offsetof(d3_pollfd,error)==8,"poll ABI");
    assert(d3_net_poll(NULL,1,0)==D3_TCP_INVALID && d3_net_poll(NULL,-1,0)==D3_TCP_INVALID);
    assert(d3_net_poll(NULL,0,-2)==D3_TCP_INVALID);
    assert(d3_tcp_connect_async(NULL,port)==D3_TCP_INVALID);
    assert(d3_tcp_connect_async("",port)==D3_TCP_INVALID);
    assert(d3_tcp_connect_async("echo.test",0)==D3_TCP_INVALID);
    assert(d3_tcp_connect_async("::1",port)==D3_TCP_INVALID);
    assert(d3_tcp_connect_async("[2001:db8::1]",port)==D3_TCP_INVALID);
    assert(d3_tcp_connect_async("echo.test:80",port)==D3_TCP_INVALID);
    assert(d3_tcp_connect("::ffff:10.0.2.2",port,100)==D3_TCP_INVALID);
    char name[]="echo.test";
    unsigned before=reads+writes;
    int slow=d3_tcp_connect_async("drop.test",port);
    int fast=d3_tcp_connect_async(name,port);
    int fail=d3_tcp_connect_async("gone.test",port);
    int cancel=d3_tcp_connect_async("drop.test",port);
    assert(slow>0 && fast>0 && fail>0 && cancel>0);
    assert(d3_tcp_connect_async("echo.test",port)==D3_TCP_BUSY);
    uint32_t local=42;
    uint16_t source=99;
    assert(d3_tcp_getsockname(fast,&local,&source)==D3_TCP_AGAIN);
    assert(d3_tcp_getsockname(fast,NULL,&source)==D3_TCP_INVALID);
    assert(d3_tcp_getsockname(fast,&local,NULL)==D3_TCP_INVALID);
    assert(d3_tcp_getsockname(0,&local,&source)==D3_TCP_INVALID);
    assert(local==42 && source==99 && wifi_net_status()==0);
    assert(before==reads+writes);
    memset(name,'x',sizeof(name)); // The API must own a copy.
    assert(d3_tcp_close(cancel)==0);
    // A pending packet on the transport holds both RX and TX tokens.
    assert(!d3_net_poll(NULL,0,0) && reads+writes==before);
    tx_state=1;
    assert(!d3_net_poll(NULL,0,0));
    uint8_t byte;
    assert(d3_tcp_recv(slow,&byte,1,0)==D3_TCP_AGAIN);
    assert(d3_tcp_send(slow,get,1,0)==D3_TCP_AGAIN);
    d3_pollfd a[]={{slow,D3_POLLOUT,1,1},{fast,D3_POLLOUT,1,1},
                   {fail,0,1,1},{-1,D3_POLLIN,1,1}};
    bool missing=false, ready=false, assigned=false;
    uint32_t start=wifi_net_millis();
    while (!ready || !missing) {
        int n=d3_net_poll(a,4,0);
        assert(n>=0 && !a[0].revents && !a[0].error && !a[3].revents && !a[3].error);
        assert(n==!!a[1].revents+!!a[2].revents);
        if (syn_port && !ready) {
            before=reads+writes;
            assert(!d3_tcp_getsockname(fast,&local,&source) && before==reads+writes);
            assert(local==syn_address && source==syn_port);
            assigned=true;
        }
        if (a[2].revents) {
            assert(d3_tcp_getsockname(fail,&local,&source)==D3_TCP_RESOLVE);
            assert(a[2].revents==D3_POLLERR && a[2].error==D3_TCP_RESOLVE);
            assert(d3_tcp_send(fail,get,1,0)==D3_TCP_RESOLVE);
            assert(!d3_tcp_close(fail));
            a[2].fd=-1;
            missing=true;
        }
        if (a[1].revents) {
            assert(a[1].revents==D3_POLLOUT && !a[1].error);
            ready=true;
            a[1].events=0;
        }
        assert(wifi_net_millis()-start<6000);
    }
    assert(!d3_net_poll(a,4,3)); // Short waits leave the lookup pending.
    a[1].events=D3_POLLOUT;
    assert(d3_net_poll(a,4,-1)==1 && a[1].revents==D3_POLLOUT);
    assert(assigned && wifi_net_status()==1);
    assert(d3_tcp_getsockname(slow,&local,&source)==D3_TCP_AGAIN);
    assert(!memcmp(&local,(uint8_t[]){10,0,2,15},4) && source==syn_port);
    assert(!d3_tcp_close(slow));
    assert(d3_net_poll(a,4,0)==2 && a[0].revents==D3_POLLNVAL && a[0].error==D3_TCP_INVALID);
    assert(a[1].revents==D3_POLLOUT && !a[1].error);
    a[0].fd=-1;
    assert(d3_tcp_send(fast,get,sizeof(get)-1,0)==sizeof(get)-1);
    a[1].events=D3_POLLIN;
    char body[sizeof(page)];
    unsigned received=0;
    for (;;) {
        assert(d3_net_poll(a,4,2000)==1 && !a[0].revents && !a[0].error);
        assert(a[1].revents&D3_POLLIN);
        assert(!a[1].error && d3_net_poll(a,4,0)==1); // Level triggered.
        int n=d3_tcp_recv(fast,body+received,1,0);
        if (!n) {
            assert(a[1].revents&D3_POLLHUP);
            break;
        }
        assert(n==1 && ++received<sizeof(body));
    }
    assert(received==sizeof(page)-1 && !memcmp(body,page,received));
    assert(!d3_tcp_getsockname(fast,&local,&source) && source==syn_port);
    assert(!d3_tcp_close(fast));
    assert(d3_tcp_getsockname(fast,&local,&source)==D3_TCP_INVALID);
    puts("Async HTTP, concurrent DNS, cancel, error, stale handle and drain to EOF passed");
}

static void expiry(void)
{
    d3_pollfd p={.fd=d3_tcp_connect_async("drop.test",80),.events=D3_POLLOUT};
    assert(p.fd>0 && !d3_net_poll(&p,1,0));
    epoch-=30001;
    ap_beacon();
    assert(d3_net_poll(&p,1,0)==1 && p.revents==D3_POLLERR && p.error==D3_TCP_TIMEOUT);
    assert(!d3_tcp_close(p.fd));
    // Cancel before a network pass and while a query is in flight.
    for (unsigned i=0;i<12;++i) {
        int old=p.fd;
        p.fd=d3_tcp_connect_async("drop.test",80);
        assert(p.fd>0 && p.fd!=old);
        if (i%2) assert(!d3_net_poll(&p,1,0));
        assert(!d3_tcp_close(p.fd));
    }
}

static void lookup(void)
{
    uint32_t ips[D3_DNS_MAX_ADDRESSES+1]={0};
    ips[0]=42;
    const char *bad[]={NULL,"",".","::1","echo.test:80","http://echo.test",
                       "a..test","echo.test..","a b","\xff",
                       "1234567890123456789012345678901234567890123456789012345678901234.test"};
    unsigned before=reads+writes;
    for (size_t i=0;i<sizeof(bad)/sizeof(*bad);++i)
        assert(d3_dns_resolve_ipv4(bad[i],ips,1,20)==D3_TCP_INVALID);
    assert(d3_dns_resolve_ipv4("echo.test",NULL,1,20)==D3_TCP_INVALID);
    assert(d3_dns_resolve_ipv4("echo.test",ips,0,20)==D3_TCP_INVALID);
    assert(d3_dns_resolve_ipv4("echo.test",ips,1,0)==D3_TCP_INVALID);
    assert(ips[0]==42 && d3_dns_resolve_ipv4("198.51.100.37",ips,1,1)==1);
    assert(!memcmp(ips,(uint8_t[]){198,51,100,37},4) && before==reads+writes);

    // Leave a lookup in each TCP slot. A standalone query must not need
    // a free socket or consume the result of any other request.
    int sockets[4];
    for (int i=0;i<4;++i) {
        sockets[i]=d3_tcp_connect_async("drop.test",80);
        assert(sockets[i]>0);
    }
    assert(d3_net_poll(NULL,0,0)==0);
    ips[0]=42;
    // A pending resolver must release the network between service passes.
    int id=d3_dns_start_ipv4("drop.test",2000);
    assert(id>0 && d3_dns_start_ipv4("dual.test",20)==D3_NET_BUSY);
    assert(d3_dns_poll_ipv4(id,NULL,1)==D3_NET_INVALID);
    assert(d3_dns_poll_ipv4(id,ips,1)==D3_NET_AGAIN && ips[0]==42);
    assert(!d3_net_poll(NULL,0,0));
    assert(!d3_dns_cancel(id) && d3_dns_cancel(id)==D3_NET_INVALID);
    assert(d3_dns_poll_ipv4(id,ips,1)==D3_NET_INVALID);
    id=d3_dns_start_ipv4("drop.test",10);
    assert(id>0);
    int status;
    do {
        status=d3_dns_poll_ipv4(id,ips,1);
    } while (status==D3_NET_AGAIN);
    assert(status==D3_NET_TIMEOUT && ips[0]==42);
    char hostname[]="dual.test";
    id=d3_dns_start_ipv4(hostname,2000);
    hostname[0]='x';
    assert(id>0);
    do {
        status=d3_dns_poll_ipv4(id,ips,8);
    } while (status==D3_NET_AGAIN);
    assert(status==2 && !memcmp(ips,(uint8_t[]){10,0,2,2,10,0,2,3},8));
    assert(d3_dns_poll_ipv4(id,ips,8)==D3_NET_INVALID);
    ips[0]=42;
    for (int i=0;i<6;++i)
        assert(d3_dns_resolve_ipv4("drop.test",ips,1,10)==D3_TCP_TIMEOUT);
    assert(d3_dns_resolve_ipv4("gone.test",ips,1,2000)==D3_TCP_RESOLVE);
    assert(ips[0]==42);
    ips[1]=99;
    assert(d3_dns_resolve_ipv4("many.test",ips,1,2000)==1 && ips[1]==99);
    assert(d3_dns_resolve_ipv4("dual.test.",ips,8,2000)==2);
    assert(!memcmp(ips,(uint8_t[]){10,0,2,2,10,0,2,3},8));
    ips[8]=42;
    assert(d3_dns_resolve_ipv4("many.test",ips,9,2000)==8 && ips[8]==42);
    for (int i=0;i<8;++i)
        assert(!memcmp(ips+i,(uint8_t[]){10,0,2,2+i},4));
    for (int i=0;i<4;++i) assert(!d3_tcp_close(sockets[i]));
    puts("IPv4 DNS, network byte order, capacity, duplicates, timeout and 4 concurrent lookups passed");
}

// The peer acknowledges our last byte and FIN but leaves its side open
// until the next connection. Keep the other three slots occupied.
static void reuse_after_close(uint16_t port)
{
    int old=d3_tcp_connect("10.0.2.2",port,2000);
    assert(old>0);
    int pending[3];
    for (int i=0;i<3;++i) {
        pending[i]=d3_tcp_connect_async("drop.test",port);
        assert(pending[i]>0);
    }
    tx_state=0;
    assert(d3_tcp_send(old,"a",1,0)==1);
    assert(!d3_tcp_close(old));
    assert(d3_tcp_connect_async("10.0.2.2",port)==D3_NET_BUSY);
    // An application byte is still queued. Even under pressure the slot
    // cannot be reclaimed when only the final-ACK grace period has elapsed.
    epoch-=4000;
    ap_beacon();
    assert(!d3_net_poll(NULL,0,0));
    assert(d3_tcp_connect_async("10.0.2.2",port)==D3_NET_BUSY);
    tx_state=1;
    uint32_t start=wifi_net_millis();
    int next;
    do {
        assert(!d3_net_poll(NULL,0,2));
        next=d3_tcp_connect_async("10.0.2.2",port);
    } while (next==D3_NET_BUSY && wifi_net_millis()-start<2000);
    assert(next>0 && next!=old);
    printf("Reused an acknowledged TCP close after %u ms with three pending clients\n",
           (unsigned)(wifi_net_millis()-start));
    uint8_t byte;
    assert(d3_tcp_recv(next,&byte,1,2000)==1 && byte=='b');
    assert(!d3_tcp_recv(next,&byte,1,2000));
    assert(!d3_tcp_close(next));
    for (int i=0;i<3;++i) assert(!d3_tcp_close(pending[i]));
}

static void client_test(int mode,uint16_t port)
{
    epoch = wifi_net_millis()+150;  // Cross the wrapping clock during TCP retry.
    ap_connect(mode,mode==3,mode==3,false,NULL);
    uint32_t ip=42;
    uint16_t local_port=99;
    assert(wifi_net_status()==D3_TCP_OFFLINE);
    assert(d3_udp_open(0)==D3_NET_OFFLINE);
    assert(d3_tcp_getsockname(1,&ip,&local_port)==D3_TCP_OFFLINE && local_port==99);
    assert(d3_dns_resolve_ipv4("echo.test",&ip,1,20)==D3_TCP_OFFLINE && ip==42);
    assert(d3_tcp_connect("echo.test",1,1) == D3_TCP_OFFLINE);
    assert(d3_tcp_connect_async("echo.test",1)==D3_TCP_OFFLINE);
    assert(d3_net_poll(NULL,0,0)==D3_TCP_OFFLINE);
    assert(wifi_net_start(mac,0) == D3_TCP_INVALID);
    assert(wifi_net_attach(mac,1234,NULL,wifi_net_read,wifi_net_write,NULL)==D3_TCP_INVALID);
    assert(!wifi_net_attach(mac,1234,wifi_net_millis,wifi_net_read,wifi_net_write,tx_ready));
    assert(wifi_net_start(mac,1234)==D3_TCP_BUSY);
    udp_before_dhcp();
    assert(d3_dns_resolve_ipv4("echo.test",&ip,1,8)==D3_TCP_TIMEOUT && ip==42);
    assert(d3_tcp_connect("",80,50)==D3_TCP_INVALID);
    assert(d3_tcp_connect(NULL,80,50)==D3_TCP_INVALID);
    assert(d3_tcp_connect("echo.test",0,50)==D3_TCP_INVALID);
    assert(d3_tcp_connect("echo.test",80,0)==D3_TCP_INVALID);
    event_loop(port);
    datagrams();
    int fd=d3_tcp_connect("echo.test",port,7000);
    if (fd<=0) fprintf(stderr,"TCP connect failed (%d)\n",fd);
    assert(fd>0);
    uint8_t buf[PAYLOAD],got[PAYLOAD];
    assert(d3_tcp_recv(fd,got,1,0)==D3_TCP_AGAIN);
    assert(d3_tcp_recv(fd,got,1,8)==D3_TCP_TIMEOUT);
    assert(d3_tcp_send(fd,NULL,1,0)==D3_TCP_INVALID && !d3_tcp_send(fd,NULL,0,0));
    for (unsigned i=0; i<PAYLOAD; ++i) buf[i]=31*i+(i>>8);
    size_t sent=0,received=0;
    while (received<PAYLOAD) {
        if (sent<PAYLOAD) {
            int n=d3_tcp_send(fd,buf+sent,PAYLOAD-sent,0);
            assert(n>0 || n==D3_TCP_AGAIN);
            if (n>0) sent+=n;
        }
        int n=d3_tcp_recv(fd,got+received,PAYLOAD-received,2);
        assert(n>0 || n==D3_TCP_TIMEOUT);
        if (n>0) received+=n;
    }
    assert(sent==PAYLOAD && !memcmp(buf,got,PAYLOAD));
    assert(d3_tcp_recv(fd,got,1,1000)==0);
    assert(!d3_tcp_close(fd) && d3_tcp_close(fd)==D3_TCP_INVALID);
    reuse_after_close(port);
    assert(d3_tcp_connect("drop.test",port,125)==D3_TCP_TIMEOUT);
    // Four simultaneous sockets. Reusing a slot cannot revive a stale handle.
    int sockets[4];
    uint16_t ports[4];
    for (unsigned i=0;i<4;++i) {
        sockets[i]=d3_tcp_connect(i ? "10.0.2.2" : "echo.test",port,2000);
        assert(sockets[i]>0 && sockets[i]!=fd);
        uint32_t local;
        assert(!d3_tcp_getsockname(sockets[i],&local,&ports[i]));
        assert(local==syn_address && ports[i] && ports[i]==syn_port);
        for (unsigned j=0;j<i;++j) assert(ports[j]!=ports[i]);
    }
    mixed_sockets(sockets);
    for (unsigned i=0;i<4;++i) assert(d3_tcp_send(sockets[i],buf+i,1,1000)==1);
    assert(d3_tcp_connect("10.0.2.2",port,2000)==D3_TCP_BUSY);
    assert(d3_tcp_getsockname(fd,&ip,&local_port)==D3_TCP_INVALID && ip==42 && local_port==99);
    assert(d3_tcp_recv(fd,got,1,0)==D3_TCP_INVALID);
    for (unsigned i=0;i<4;++i) {
        uint32_t local;
        assert(!d3_tcp_getsockname(sockets[i],&local,&local_port) && local_port==ports[i]);
        assert(d3_tcp_recv(sockets[i],got,1,2000)==1 && got[0]==buf[i]);
        assert(d3_tcp_recv(sockets[i],got,1,1000)==0);
    }
    // The radio cannot send any FIN. Leave a byte queued on the final
    // socket to distinguish it from the three drained connections.
    tx_state=0;
    assert(d3_tcp_send(sockets[3],"q",1,0)==1);
    for (unsigned i=0;i<4;++i) assert(!d3_tcp_close(sockets[i]));
    assert(d3_tcp_connect_async("echo.test",port)==D3_TCP_BUSY);
    epoch-=2000;
    ap_beacon();
    assert(!d3_net_poll(NULL,0,0));
    assert(d3_tcp_connect_async("echo.test",port)==D3_TCP_BUSY);
    epoch-=2000;
    ap_beacon();
    assert(!d3_net_poll(NULL,0,0));
    for (unsigned i=0;i<3;++i) {
        sockets[i]=d3_tcp_connect_async("echo.test",port);
        assert(sockets[i]>0);
    }
    assert(d3_tcp_connect_async("echo.test",port)==D3_NET_BUSY);
    epoch-=26001;
    ap_beacon();
    assert(!d3_net_poll(NULL,0,0));
    sockets[3]=d3_tcp_connect_async("echo.test",port);
    assert(sockets[3]>0);
    puts("Drained closes yield under pressure while queued bytes keep their deadline");
    for (unsigned i=0;i<4;++i) assert(!d3_tcp_close(sockets[i]));
    tx_state=1;
    expiry();
    lookup();
    resolver_collision();
    int pending=d3_tcp_connect_async("drop.test",80);
    int udp=d3_udp_open(0);
    assert(udp>0 && udp!=pending);
    assert(pending>0 && !d3_net_poll(NULL,0,0));
    unplugged = true;
    assert(d3_dns_resolve_ipv4("echo.test",&ip,1,30)==D3_TCP_OFFLINE && ip==42);
    assert(wifi_net_status()==D3_TCP_CLOSED);
    assert(d3_udp_recvfrom(udp,got,1,NULL,NULL,0)==D3_NET_OFFLINE);
    assert(d3_tcp_getsockname(pending,&ip,&local_port)==D3_TCP_OFFLINE);
    d3_pollfd lost={pending,D3_POLLIN,42,42};
    assert(d3_net_poll(&lost,1,0)==D3_TCP_OFFLINE && !lost.revents && !lost.error);
    assert(d3_net_poll(NULL,0,0)==D3_NET_OFFLINE);
    wifi_net_stop();
    unplugged = false;
    assert(!wifi_net_start(mac,9876) && d3_tcp_recv(fd,got,1,0)==D3_TCP_INVALID);
    assert(d3_udp_close(udp)==D3_NET_INVALID);
    wifi_net_stop();
    tx_state=-1;
    assert(!wifi_net_attach(mac,4321,wifi_net_millis,wifi_net_read,wifi_net_write,tx_ready));
    assert(d3_net_poll(NULL,0,0)==D3_NET_OFFLINE);
    wifi_net_stop();
    puts("TCP local endpoints match the wire during handshake, at EOF and across slot reuse");
    ap_close();
}
