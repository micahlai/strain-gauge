#ifndef CAN_SCOPE_H
#define CAN_SCOPE_H

// Four Classic CAN frames carry one simultaneous sample from all eight channels.
// Each frame contains a little-endian 16-bit sample number and two ADC words
// in their original signed, big-endian 24-bit format.
enum {
    CAN_SCOPE_FIRST_ID = 0x520,
    CAN_SCOPE_PARTS = 4,
    CAN_SCOPE_DECIMATION = 16, // 4 kS/s ADC -> 250 sample sets/s on CAN.
    CAN_SCOPE_SERIAL_TAG = '5',
};

#endif
