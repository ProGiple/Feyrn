// test {"ref": "§29", "modes": ["check"]}
import feyrn.net.TcpSocket;
class Probe {
    ready (bool) {
        link -arg socket: TcpSocket;
        return socket.isOpen;
    }
    main {
        Console.log <- 1;
    }
}
