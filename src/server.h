#ifndef SERVER_H
#define SERVER_H

#include <stdio.h>
#include <vector>
#include <rtmidi/RtMidi.h>

using std::vector;

typedef unsigned char byte;

typedef enum SysexState {
  SYSEX_WAITING,
  SYSEX_PROCESSING,
  SYSEX_DONE
} SysexState;

class Server {
public:
  Server();

  void list_all_devices();
  void send_file_or_bytes(char **words);

  void open_input(const char *port_num_or_name);
  void open_output(const char *port_num_or_name);

  void receive_and_print_sysex_bytes();
  void receive_and_save_sysex(const char * const output_path);
  void read_and_send_sysex_bytes(const char * const input_path);

  void monitor_midi();

  bool is_input_open() { return input != nullptr; }
  bool is_output_open() { return output != nullptr; }

  // only public for testing
  void hex_word_to_bytes(const char * const word, vector<byte> &bytes);

protected:
  RtMidiIn *input;
  RtMidiOut *output;
  SysexState sysex_state;
  size_t sysex_offset;
  vector <byte> bytes;

  void list_devices(const char *title, RtMidi *io);
  void open_device(RtMidi *io, const char *port_num_or_name);
  int port_number_matching_name(RtMidi *io, const char *name, bool match_inputs);
  byte char_to_nibble(const char ch);
  void send_hex_file_bytes(char *fname);
  void send_bin_file_bytes(char *fname);
  void send_hex_bytes(char **words);
  void send_bytes(vector<byte> &bytes);
  void print_message(vector<byte> &msg);
  void print_note(vector<byte> &msg, const char * const name);
  void print_three_byte_chan(vector<byte> &msg, const char * const name);
  void print_two_byte(vector<byte> &msg, const char * const name);
  void print_four_sysex_bytes(vector<byte> &msg);
  void print_sys_common(vector<byte> &msg);

  void print_sysex_bytes();
  void print_sysex_line(size_t offset);
  void end_sysex_print();

  void wait_for_message();
};

#endif /* SERVER_H */
