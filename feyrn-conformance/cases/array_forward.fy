// test {"ref": "FY-023", "out": "1234\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        items: int[] = [1,2,3,4];
        sum: int = 0;
        for n in items {
            sum = sum * 10 + n;
        } Console.log <- sum;
    }
}
