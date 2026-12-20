"""在同一个 WSL Ubuntu 的第二个终端运行。"""
import socket
import time

with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
    s.bind(('127.0.0.1', 0))
    s.settimeout(5)
    for data, port in [(b'D',32001),(b'A',32000),(b'B',32000),(b'C',32000)]:
        s.sendto(data, ('127.0.0.1', port))
        print('sent', data, port)
        if data == b'D':
            time.sleep(0.3)
    seen = []
    try:
        for _ in range(4):
            data, peer = s.recvfrom(1024)
            print('echo', data, peer)
            seen.append((data,peer[1]))
    except socket.timeout:
        raise SystemExit('FAIL: timeout. Check QEMU startup and udpcheck output.')
    if sorted(seen) != [(b'A',32000),(b'B',32000),(b'C',32000),(b'D',32001)]:
        raise SystemExit('FAIL: unexpected replies')
    print('host: PASS')
