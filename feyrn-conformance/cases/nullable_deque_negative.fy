// test {"ref": "FY-043", "out": "-1\n", "modes": ["vm", "fbc"]}
import feyrn.util.*;
class Probe {
    main {
        q = new ArrayDeque<int>;
        q.addLast <- -1;
        Console.log <- q.poll ?? 42;
    }
}
