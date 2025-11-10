#ifndef APP_STATE_MANAGER_H
#define APP_STATE_MANAGER_H

// This enum defines the "state" of our slave device.
// The Raspberry Pi will set this state via an SPI command.
typedef enum {
    STATE_IDLE,         // Do nothing, ignore CSI packets
    STATE_MONITORING,   // Actively process CSI packets
    STATE_CALIBRATING   // (We will use this in the next step)
} system_state_t;

typedef struct {
    float phase_deg;
    int8_t rssi;
    bool valid; // Flag to show if we've captured anything
} cal_snapshot_t;

typedef struct {
    float phase_deg_sum; // We will sum all the phases
    int packet_count;    // We will count how many packets we got
    int8_t rssi_sum;     // We can average RSSI too
    bool valid;          // Flag to show if we have *any* data
} cal_data_buffer_t;

// This variable will be shared across tasks.
// 'volatile' ensures the compiler always reads its fresh value.
extern volatile system_state_t g_current_state;

#endif // APP_STATE_MANAGER_H