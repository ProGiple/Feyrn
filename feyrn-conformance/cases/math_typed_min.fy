// test {"ref": "§38 Math", "out": "-17\n"}
import feyrn.util.*;
class Probe {
    main {
        a: int = -17;
        Console.log <- Math.min <- a, 4;
    }
}
