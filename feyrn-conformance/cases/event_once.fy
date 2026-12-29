// test {"ref": "§36", "out": "once\n0\n", "modes": ["vm", "fbc"]}
import feyrn.util.*;
class Ping {
    contract this public Event;
    public field id: string = "P";
    public field timestamp: long = 0L;
}
class Probe {
    main {
        scoped bus = new EventBus;
        bus.once <- classOf(Ping), ([e] => Console.log <- "once");
        bus.fire <- classOf(Ping), new Ping;
        bus.fire <- classOf(Ping), new Ping;
        Console.log <- bus.totalListeners;
    }
}
