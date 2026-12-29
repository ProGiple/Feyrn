// test {"ref": "§1.4", "out": "2\n", "modes": ["vm", "fbc"]}
import feyrn.util.*;
class Probe {
    main {
        s: ArrayList<int> = new ArrayList<> ..add <- 8 ..add <- 9;
        Console.log <- s.size;
    }
}
