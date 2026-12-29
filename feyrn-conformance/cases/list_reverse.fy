// test {"ref": "FY-023", "out": "4321\n", "modes": ["vm", "fbc"]}
import feyrn.util.*;
class Probe {
    main {
        items: ArrayList<int> = new ArrayList<int>;
        for i in 1..4 {
            items.add <- i;
        } sum: int = 0;
        for-reverse n in items {
            sum = sum * 10 + n;
        } Console.log <- sum;
    }
}
