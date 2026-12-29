// test {"ref": "§38 Collections", "out": "8\n12\n", "modes": ["vm", "fbc"]}
import feyrn.util.*;
class Probe {
    main {
        ts = new TreeSet<int>;
        ts.add <- 3;
        ts.add <- 12;
        ts.add <- 8;
        Console.log <- ts.floor <- 10 .. ?? -1;
        Console.log <- ts.ceiling <- 10 .. ?? -1;
    }
}
