/* include after kernel/types.h */
struct rustnet_udp_meta {
  uint src;
  uint offset;
  uint len;
  ushort sport;
  ushort dport;
};

uint rustnet_probe(uint);
ushort rustnet_checksum(const uchar *, uint);
ushort rustnet_udp_sum(const uchar *, uint);
int rustnet_echo_match(const uchar *, uint, uint, uint, ushort, ushort);
int rustnet_udp_parse(const uchar *, uint, struct rustnet_udp_meta *);
int rustnet_icmp_reply(const uchar *, uint, uint, uchar *, uint);
int rustnet_arp_reply(const uchar *, uint, uint, const uchar *, uchar *, uint);
