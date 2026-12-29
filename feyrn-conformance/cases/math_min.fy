// test {"ref": "§38 Math", "out": "-17\n", "probe": true}
import feyrn.util.*;
class Probe {
    main {
        Console.log <- Math.min <- -17, 4;
    }
}
