// test {"ref": "§38 Math", "out": "18\n"}
import feyrn.util.*;
class Probe {
    main {
        a: int = 22;
        Console.log <- Math.clamp <- a, 8, 18;
    }
}
