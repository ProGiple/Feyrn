// test {"ref": "§38 Collections", "out": "1257\n", "modes": ["vm", "fbc"]}
import feyrn.util.*;
class Probe {
    main {
        arr: int[] = [7, 2, 5, 1];
        Arrays.sortInt <- arr;
        Console.log <- "$[arr[0]]$[arr[1]]$[arr[2]]$[arr[3]]";
    }
}
