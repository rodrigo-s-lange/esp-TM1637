# AT Commands

## Query

```text
AT+TM1637?
```

Shows:

- initialization state
- configuration state
- configured pins
- brightness
- display power state
- supported commands

## Configure

```text
AT+TM1637=CFG,<clk>,<dio>[,<brightness>[,ON|OFF]]
```

Examples:

```text
AT+TM1637=CFG,4,5
AT+TM1637=CFG,4,5,3
AT+TM1637=CFG,4,5,7,ON
```

## Show text

```text
AT+TM1637=TEXT,<text>
```

Examples:

```text
AT+TM1637=TEXT,1234
AT+TM1637=TEXT,AbCd
AT+TM1637=TEXT,12.3
```

## Show integer

```text
AT+TM1637=INT,<value>
```

Examples:

```text
AT+TM1637=INT,123
AT+TM1637=INT,-42
```

## Raw segments

```text
AT+TM1637=RAW,<b0>,<b1>,<b2>,<b3>
```

Example:

```text
AT+TM1637=RAW,0x3F,0x06,0x5B,0x4F
```

## Brightness

```text
AT+TM1637=BRIGHT,<0..7>[,ON|OFF]
```

Examples:

```text
AT+TM1637=BRIGHT,0
AT+TM1637=BRIGHT,7,ON
AT+TM1637=BRIGHT,3,OFF
```

## Clear

```text
AT+TM1637=CLEAR
```
