// test {"ref": "§36", "out": "0\n", "modes": ["vm", "fbc"]}
import feyrn.util.*;
class Ping {
    contract this public Event;
    public field id: string = "P";
    public field timestamp: long = 0L;
}
class Probe {
    main {
        scoped bus = new EventBus;
        bus.on <- classOf(Ping), ([e] => Console.log <- "ping");
        bus.clear;
        Console.log <- bus.totalListeners;
    }
}
