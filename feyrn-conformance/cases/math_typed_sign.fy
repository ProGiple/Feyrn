// test {"ref": "§38 Math", "out": "-1\n"}
import feyrn.util.*;
class Probe {
    main {
        a: int = -10;
        Console.log <- Math.sign <- a;
    }
}
