#!/usr/bin/env python3
"""Minimal local RakNet peer for MTU/fragment regression tests, not a game server.
Run: python tests/rak/mtu_harness.py ./build/rak_mtu_selftest
"""
import os
import socket
import struct
import subprocess
import sys
import threading
import time

MAGIC = bytes.fromhex('00ffff00fefefefefdfdfdfd12345678')
ADDR = bytes([4, 128, 255, 255, 254, 0, 0])
BLANK = bytes([4, 255, 255, 255, 255, 0, 0])

def u24(n): return n.to_bytes(3, 'little')
def read24(b): return int.from_bytes(b, 'little')
def pattern(n): return bytes((i*7 + i//251) & 255 for i in range(n))

class Peer:
    def __init__(self, limit):
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind(('127.0.0.1', 0))
        self.sock.settimeout(.05)
        self.limit = limit
        self.mtu = 0
        self.seq = self.msg = self.order = self.sid = 0
        self.parts = {}
        self.seen = set()
        self.sent = {}
        self.drop_rx = True
        self.drop_tx = True
        self.dropped_fragment = None
        self.dropped_nak = False
        self.probes = []
        self.large_inbound = 0
        self.large_outbound = 0
        self.finished = False
        self.error = None

    def send(self, data, addr):
        if len(data) + 28 > self.limit:
            self.large_outbound += 1
            return
        self.sock.sendto(data, addr)

    def frames(self, payload, addr):
        chunk = self.mtu - 28 - 24
        pieces = [payload[i:i+chunk] for i in range(0, len(payload), chunk)]
        for i, part in enumerate(pieces):
            split = len(pieces) > 1
            header = bytes([0x60 | (0x10 if split else 0)]) + struct.pack('>H', len(part)*8)
            header += u24(self.msg) + u24(self.order) + b'\0'
            self.msg += 1
            if split: header += struct.pack('>IHI', len(pieces), self.sid, i)
            datagram = b'\x84' + u24(self.seq) + header + part
            self.sent[self.seq] = datagram
            self.seq += 1
            if split and self.drop_tx and i == 2:
                self.drop_tx = False
                self.dropped_fragment = self.seq - 1
                continue
            self.send(datagram, addr)
            if i % 16 == 0: time.sleep(.001)
        self.order += 1
        self.sid += 1

    def frame(self, d, addr):
        seq = read24(d[1:4]); head = d[4]; rel = head >> 5
        length = struct.unpack('>H', d[5:7])[0] // 8
        pos = 7
        if rel in (2, 3, 4):
            msg = read24(d[pos:pos+3]); pos += 3
        else: msg = None
        if rel in (1, 4): pos += 3
        if rel in (1, 3, 4): pos += 4
        split = bool(head & 16)
        if split:
            count, sid, index = struct.unpack('>IHI', d[pos:pos+10]); pos += 10
            if self.drop_rx and index == 2:
                self.drop_rx = False
                return
        self.send(b'\xc0\x00\x01\x01' + u24(seq), addr)
        if msg is not None:
            if msg in self.seen: return
            self.seen.add(msg)
        body = d[pos:pos+length]
        if split:
            parts = self.parts.setdefault(sid, {})
            parts[index] = body
            if len(parts) != count: return
            body = b''.join(parts[i] for i in range(count))
            del self.parts[sid]
        if body[0] == 9:
            self.frames(b'\x10' + ADDR + b'\0\0' + BLANK*20 + bytes(16), addr)
        elif body[0] == 0xfe:
            self.frames(b'\xfe' + (pattern(900000) if body[1:] == b'PACK' else body[1:]), addr)
        elif body[0] == 0x15:
            self.finished = True

    def run(self):
        try:
            while not self.finished:
                try: d, addr = self.sock.recvfrom(4096)
                except TimeoutError: continue
                if not d: continue
                if d[0] == 5:
                    self.probes.append(len(d)+28)
                    if len(d)+28 <= self.limit:
                        # Advertise 1492 deliberately; client must cap request2 to its probe.
                        self.send(b'\x06'+MAGIC+bytes(8)+b'\0'+struct.pack('>H',1492), addr)
                elif len(d)+28 > self.limit:
                    self.large_inbound += 1
                elif d[0] == 1:
                    ad = b'MCPE;Harness;2225;1.26.60;0;10;1234567;Perlin;Survival;1;19132;19133;'
                    self.send(b'\x1c'+d[1:9]+bytes(8)+MAGIC+struct.pack('>H',len(ad))+ad,addr)
                elif d[0] == 7:
                    self.mtu = struct.unpack('>H',d[-10:-8])[0]
                    self.send(b'\x08'+MAGIC+bytes(8)+ADDR+struct.pack('>H',1492)+b'\0',addr)
                elif d[0] == 0xa0:
                    pos=3
                    for _ in range(struct.unpack('>H',d[1:3])[0]):
                        single=d[pos]; a=read24(d[pos+1:pos+4]); pos+=4
                        z=a if single else read24(d[pos:pos+3]); pos+=0 if single else 3
                        for i in range(a,z+1):
                            if i == self.dropped_fragment and not self.dropped_nak:
                                self.dropped_nak = True
                                continue
                            if i in self.sent: self.send(self.sent[i], addr)
                elif d[0] == 0xc0: pass
                elif d[0] & 0x80: self.frame(d,addr)
        except Exception as e: self.error=e

if __name__ == '__main__':
    for limit in (1200, 1000):
        peer = Peer(limit)
        thread = threading.Thread(target=peer.run, daemon=True); thread.start()
        env = dict(os.environ); env.pop('PERLIN_RAKNET_MTU',None)
        try:
            subprocess.run([sys.argv[1],str(peer.sock.getsockname()[1])],check=True,timeout=45,env=env)
            assert peer.mtu == limit, (peer.mtu, peer.probes)
            assert peer.large_inbound == peer.large_outbound == 0
            assert not peer.drop_tx and not peer.drop_rx and peer.dropped_nak
            assert peer.error is None, peer.error
            print(f'path MTU {limit}: passed (probes={peer.probes})', flush=True)
        finally:
            peer.finished=True; thread.join(1); peer.sock.close()
