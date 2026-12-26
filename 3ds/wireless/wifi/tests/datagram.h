// SPDX-License-Identifier: GPL-3.0-only
// The same datagram and combined poll assertions run natively and on ARM11.
#pragma once

static uint32_t peer_address(void)
{
    uint32_t ip;
    memcpy(&ip,(uint8_t[]){10,0,2,2},4);
    return ip;
}

static void udp_before_dhcp(void)
{
    unsigned before=reads+writes;
    uint32_t ip=42;
    uint16_t port=99;
    int fd=d3_udp_open(0);
    assert(fd>0 && d3_udp_open(68)==D3_NET_BUSY);
    assert(d3_udp_getsockname(fd,&ip,&port)==D3_NET_AGAIN && ip==42 && port==99);
    assert(d3_udp_getsockname(fd,NULL,&port)==D3_NET_INVALID);
    assert(d3_udp_getsockname(fd,&ip,NULL)==D3_NET_INVALID);
    d3_pollfd p={fd,D3_POLLIN|D3_POLLOUT,1,1};
    assert(!d3_net_poll(&p,1,0) && !p.revents && !p.error);
    assert(d3_udp_sendto(fd,"x",1,peer_address(),3737,0)==D3_NET_AGAIN);
    assert(d3_udp_sendto(fd,"x",1,peer_address(),3737,5)==D3_NET_TIMEOUT);
    assert(!d3_udp_close(fd) && before==reads+writes);
}

static void resolver_collision(void)
{
    // Bind the same UDP port as a DNS request between its TX and RX.
    resolver_port=0;
    int tcp=d3_tcp_connect_async("gone.test",80);
    assert(tcp>0 && !d3_net_poll(NULL,0,0) && resolver_port);
    int udp=d3_udp_open(resolver_port);
    assert(udp>0);
    d3_pollfd p[]={{tcp,D3_POLLOUT,0,0},{udp,D3_POLLIN,0,0}};
    assert(d3_net_poll(p,2,500)==1);
    assert(p[0].error==D3_NET_RESOLVE && !p[1].revents);
    // An application can still query that resolver on the same socket.
    const uint8_t q[]={1,2,1,0,0,1,0,0,0,0,0,0,4,'e','c','h','o',4,'t','e','s','t',0,0,1,0,1};
    uint32_t server,source;
    uint16_t port;
    memcpy(&server,(uint8_t[]){10,0,2,3},4);
    assert(d3_udp_sendto(udp,q,sizeof(q),server,53,0)==sizeof(q));
    assert(d3_net_poll(&p[1],1,1000)==1 && p[1].revents==D3_POLLIN);
    uint8_t answer[64];
    assert(d3_udp_recvfrom(udp,answer,sizeof(answer),&source,&port,0)==sizeof(q)+16);
    assert(source==server && port==53 && !memcmp(answer,q,2) && answer[7]==1);
    assert(!d3_udp_close(udp) && !d3_tcp_close(tcp));
    puts("DNS and application UDP sharing a local port passed");
}

static void mixed_sockets(const int tcp[4])
{
    int udp[4];
    uint16_t ports[4];
    uint32_t ip;
    d3_pollfd fds[8];
    unsigned before=reads+writes;
    for (int i=0;i<4;++i) {
        udp[i]=d3_udp_open(i ? 0 : 40000);
        assert(udp[i]>0 && d3_udp_open(40000)==D3_NET_BUSY);
        assert(!d3_udp_getsockname(udp[i],&ip,&ports[i]) && ip==syn_address);
        const uint8_t *p=(const uint8_t *)&ports[i];
        unsigned port=(p[0]<<8)+p[1];
        assert(i ? port>=49152 : port==40000);
        for (int j=0;j<=i;++j) {
            assert(udp[i]!=tcp[j] && tcp[i]!=udp[j]);
            if (i!=j) assert(udp[i]!=udp[j] && ports[i]!=ports[j]);
        }
        fds[2*i]=(d3_pollfd){tcp[i],D3_POLLOUT,0,0};
        fds[2*i+1]=(d3_pollfd){udp[i],D3_POLLOUT,0,0};
    }
    assert(d3_udp_open(0)==D3_NET_BUSY && before==reads+writes);
    assert(d3_tcp_close(udp[0])==D3_NET_INVALID && d3_udp_close(tcp[0])==D3_NET_INVALID);
    assert(d3_udp_getsockname(tcp[0],&ip,&ports[0])==D3_NET_INVALID);
    assert(d3_tcp_getsockname(udp[0],&ip,&ports[0])==D3_NET_INVALID);
    assert(d3_net_poll(fds,8,0)==8);
    for (int i=0;i<8;++i) assert(fds[i].revents==D3_POLLOUT && !fds[i].error);
    assert(d3_dns_resolve_ipv4("echo.test",&ip,1,2000)==1 && ip==peer_address());
    for (uint8_t i=0;i<4;++i) {
        assert(d3_udp_sendto(udp[i],&i,1,ip,3737,1000)==1);
        fds[2*i].events=0;
        fds[2*i+1].events=D3_POLLIN;
    }
    for (int i=3;i>=0;--i) {
        uint8_t b=255;
        uint32_t from;
        uint16_t port;
        assert(d3_udp_recvfrom(udp[i],&b,1,&from,&port,1000)==1 && b==i);
        assert(from==ip && port==3737);
        assert(!d3_udp_close(udp[i]));
        fds[2*i].fd=-1;
    }
    assert(d3_net_poll(fds,8,0)==4);
    for (int i=1;i<8;i+=2)
        assert(fds[i].revents==D3_POLLNVAL && fds[i].error==D3_NET_INVALID);
    puts("One poll for four TCP and four UDP sockets, DNS and stale handles passed");
}

static void datagrams(void)
{
    int fd=d3_udp_open(40000);
    uint32_t ip=peer_address(), from=42;
    uint16_t port=99;
    uint8_t sent[D3_UDP_MAX_PAYLOAD+1], got[D3_UDP_MAX_PAYLOAD];
    for (unsigned i=0;i<sizeof(sent);++i) sent[i]=i*37;
    assert(fd>0);
    assert(d3_udp_sendto(fd,sent,sizeof(sent),ip,3737,0)==D3_NET_MSGSIZE);
    assert(d3_udp_sendto(fd,NULL,1,ip,3737,0)==D3_NET_INVALID);
    assert(d3_udp_sendto(fd,sent,1,0,3737,0)==D3_NET_INVALID);
    assert(d3_udp_sendto(fd,sent,1,ip,0,0)==D3_NET_INVALID);
    assert(d3_udp_recvfrom(fd,NULL,1,NULL,NULL,0)==D3_NET_INVALID);
    assert(d3_udp_recvfrom(fd,got,1,&from,&port,0)==D3_NET_AGAIN);
    assert(d3_udp_recvfrom(fd,got,1,&from,&port,7)==D3_NET_TIMEOUT);
    assert(from==42 && port==99);
    d3_pollfd p={fd,D3_POLLIN,42,42};
    assert(!d3_net_poll(&p,1,4) && !p.revents && !p.error);
    assert(!d3_udp_sendto(fd,NULL,0,ip,3737,1000));
    assert(d3_net_poll(&p,1,1000)==1 && p.revents==D3_POLLIN && !p.error);
    assert(d3_net_poll(&p,1,0)==1 && p.revents==D3_POLLIN);
    assert(!d3_udp_recvfrom(fd,NULL,0,&from,&port,0) && from==ip && port==3737);
    assert(!d3_net_poll(&p,1,0));
    assert(d3_udp_sendto(fd,sent,sizeof(got),from,port,1000)==sizeof(got));
    assert(d3_udp_recvfrom(fd,got,sizeof(got),NULL,NULL,1000)==sizeof(got));
    assert(!memcmp(got,sent,sizeof(got)));
    assert(d3_udp_sendto(fd,"abc",3,ip,3737,0)==3);
    assert(d3_udp_sendto(fd,"de",2,ip,3737,1000)==2);
    got[0]=77; from=42; port=99;
    assert(d3_udp_recvfrom(fd,got,1,&from,&port,1000)==D3_NET_MSGSIZE);
    assert(got[0]==77 && from==42 && port==99);
    assert(d3_udp_recvfrom(fd,got,sizeof(got),NULL,&port,1000)==2);
    assert(!memcmp(got,"de",2) && port==3737);

    // Drain queued packets before pulling another batch from the device.
    assert(d3_udp_sendto(fd,"burst",5,ip,3737,0)==5);
    for (int batch=0;batch<2;++batch) {
        assert(d3_net_poll(&p,1,1000)==1 && p.revents==D3_POLLIN);
        unsigned before=reads;
        for (int i=0;i<4;++i) {
            assert(d3_udp_recvfrom(fd,got,sizeof(got),NULL,NULL,0)==5 && !memcmp(got,"burst",5));
        }
        assert(reads==before);
    }
    assert(!d3_net_poll(&p,1,0));

    // Fill the single transmit slot while the driver is blocked.
    tx_state=0;
    assert(d3_udp_sendto(fd,"a",1,ip,3737,0)==1);
    p.events=D3_POLLOUT;
    assert(!d3_net_poll(&p,1,0));
    assert(d3_udp_sendto(fd,"b",1,ip,3737,0)==D3_NET_AGAIN);
    assert(d3_udp_sendto(fd,"c",1,ip,3737,5)==D3_NET_TIMEOUT);
    tx_state=1;
    assert(d3_net_poll(&p,1,1000)==1 && p.revents==D3_POLLOUT);
    assert(d3_udp_recvfrom(fd,got,1,&from,NULL,1000)==1 && got[0]=='a' && from==ip);
    assert(!d3_udp_sendto(fd,NULL,0,ip,3737,0));
    p.events=D3_POLLIN;
    assert(d3_net_poll(&p,1,1000)==1);
    tx_state=0;
    assert(d3_udp_sendto(fd,"x",1,ip,3737,0)==1);
    assert(!d3_udp_close(fd) && d3_udp_close(fd)==D3_NET_INVALID);
    tx_state=1;
    int next=d3_udp_open(40000);
    assert(next>0 && next!=fd && d3_net_poll(&p,1,0)==1 && p.revents==D3_POLLNVAL);
    assert(d3_udp_sendto(fd,sent,1,ip,3737,0)==D3_NET_INVALID);
    assert(d3_udp_recvfrom(next,got,1,NULL,NULL,8)==D3_NET_TIMEOUT);
    assert(!d3_udp_close(next));
    puts("UDP 0..1472 bytes, boundaries, truncation, backpressure and port reuse passed");
}
