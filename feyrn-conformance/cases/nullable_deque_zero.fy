// test {"ref": "FY-043", "out": "0\n", "modes": ["vm", "fbc"]}
import feyrn.util.*;
class Probe {
    main {
        q = new ArrayDeque<int>;
        q.addLast <- 0;
        Console.log <- q.poll ?? 42;
    }
}
