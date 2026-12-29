// test {"ref": "FY-039", "out": "1073741823\n", "probe": false}
import feyrn.util.*;
class Probe {
    main {
        Console.log <- Bits.mask <- 30;
    }
}
