#include <iostream>
#include <fstream>
#include <iomanip>
#include <ctype.h>
#include <stdio.h>
#include <strings.h>
#include <signal.h>
#include <rtmidi/RtMidi.h>
#include "consts.h"
#include "server.h"
#include "util.h"

#define BYTES_BUFSIZ 8192
#define MIDI_BUFSIZ 128
#define PM_EVENT_BUFSIZ 256
#define WAIT_FOR_SYSEX_TIMEOUT_SECS 10
// 10 milliseconds, in nanoseconds
#define SLEEP_NANOSECS 10000000L
#define HEX_FILE_NAME_INDICATOR_CHAR '@'
#define BIN_FILE_NAME_INDICATOR_CHAR '.'
#define UNDEFINED_PORT -1

#define is_realtime(b) ((b) >= CLOCK)

using namespace std;

typedef unsigned char byte;

static const char * NOTE_NAMES[] = {
  "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
};

sig_atomic_t monitoring;

Server::Server() : sysex_state(SYSEX_WAITING) {
  try {
    input = new RtMidiIn();
    output = new RtMidiOut();
  }
  catch (RtMidiError &error) {
    error.printMessage();
    exit(1);
  }
}

void Server::list_devices(const char *title, RtMidi *io) {
  cout << title << ":\n";
  for (int i = 0; i < io->getPortCount(); ++i) {
    string name = io->getPortName(i);
    const char *q = (name[0] == ' ' || name[name.length()-1] == ' ') ? "\"" : "";
    cout << "  " << setw(2) << i << ": " << q << name << q << "\n";
  }
}

void Server::list_all_devices() {
  list_devices("Inputs", input);
  list_devices("Outputs", output);
}

void Server::open_device(RtMidi *io, const char *port_num_or_name) {
  int port;
  if (isdigit(port_num_or_name[0]))
    port = atoi(port_num_or_name);
  else
    port = port_number_matching_name(io, port_num_or_name, false);
  try {
    io->openPort(port);
  }
  catch (RtMidiError &error) {
    error.printMessage();
  }
}

void Server::open_input(const char *port_num_or_name) {
  if (input->isPortOpen())
    input->closePort();
  open_device(input, port_num_or_name);
}

void Server::open_output(const char *port_num_or_name) {
  if (output->isPortOpen())
    output->closePort();
  open_device(output, port_num_or_name);
}

int Server::port_number_matching_name(RtMidi *io, const char *name, bool match_inputs) {
  for (int i = 0; i < io->getPortCount(); ++i) {
    string port_name = io->getPortName(i);
    if (strncasecmp(name, port_name.c_str(), BUFSIZ) == 0)
      return i;
  }
  return UNDEFINED_PORT;
}

void Server::receive_and_print_sysex_bytes() {
  bytes.clear();
  while (bytes[0] != SYSEX)
    wait_for_message();
  print_sysex_bytes();
}

void Server::receive_and_save_sysex(const char * const output_path) {
  bytes.clear();
  while (bytes[0] != SYSEX)
    wait_for_message();

  FILE *fp = fopen(output_path, "w");
  if (fp == nullptr) {
    perror("error opening output file");
    return;
  }
  fwrite(bytes.data(), sizeof(byte), bytes.size(), fp);
  fclose(fp);
}

void Server::read_and_send_sysex_bytes(const char * const input_path) {
  ifstream file(input_path, ios::binary);
  if (!file) {
    throw ios_base::failure("Failed to open the file.");
  }

  // Seek to the end to determine the file size
  file.seekg(0, ios::end);
  streamsize file_size = file.tellg();
  file.seekg(0, ios::beg);

  // Create a vector to hold the bytes
  vector<byte> sysex(file_size);

  // Read the file contents into the vector
  if (!file.read(reinterpret_cast<char*>(sysex.data()), file_size)) {
    throw ios_base::failure("Failed to read the file.");
  }

  output->sendMessage(&sysex);
}

void stop_monitoring(int _sig) {
  monitoring = 0;
}

void Server::monitor_midi() {
  struct timespec rqtp = {0, SLEEP_NANOSECS};
  time_t start_time = time(nullptr);
  struct sigaction action = {stop_monitoring, SIGINT, SA_RESETHAND};
  vector<byte> bytes;

  sigaction(SIGINT, &action, nullptr);

  monitoring = 1;
  while (monitoring == 1) {
    wait_for_message();
    print_message(bytes);
  }
}

byte Server::char_to_nibble(const char ch) {
    switch (ch) {
    case '0': case '1': case '2': case '3': case '4':
    case '5': case '6': case '7': case '8': case '9':
      return (byte)(ch - '0');
      break;
    case 'a': case 'b': case 'c': case 'd': case 'e': case 'f':
      return (byte)(ch - 'a' + 10);
      break;
    case 'A': case 'B': case 'C': case 'D': case 'E': case 'F':
      return (byte)(ch - 'A' + 10);
      break;
    default:
      throw "error";
    }
}

/*
 * Turns `word` into one or more bytes and stores them into `bytes`. Returns
 * a pointer to the byte AFTER the last byte stored in `bytes`.
 *
 * If `word` contains an odd number of characters greater than 1, an error
 * message is output and the last character is ignored.
 */
void Server::hex_word_to_bytes(const char * const word, vector<byte> &bytes) {
  if (*word == 0)
    return;

  if (word[1] == 0) {
    bytes.push_back(char_to_nibble(word[0]));
    return;
  }

  const char *p = (const char *)word;
  while (*p) {
    if (*(p+1) == 0) {
      cerr << "error: odd number of hex digits seen, last byte dropped" << endl;
      return;
    }
    bytes.push_back((char_to_nibble(*p) << 4) + char_to_nibble(*(p+1)));
    p += 2;
  }
}

void Server::send_hex_file_bytes(char *fname) {
  vector<byte> bytes;
  char line[BUFSIZ], *words[MAX_WORDS];
  int i, offset = 0;

  FILE *fp = fopen(fname, "r");
  while (fgets(line, BUFSIZ, fp) != 0) {
    split_line_into_words(line, words);
    for (i = 0; words[i]; ++i) {
      if (words[i][0] == '#')
        break;
      hex_word_to_bytes(words[i], bytes);
    }
  }
  fclose(fp);
  send_bytes(bytes);
}

void Server::send_bin_file_bytes(char *fname) {
  vector<byte> bytes;
  byte buf[BYTES_BUFSIZ];
  size_t num_read;
  int i, offset = 0;

  FILE *fp = fopen(fname, "rb");
  while ((num_read = fread(buf, 1, BYTES_BUFSIZ, fp)) > 0) {
    for (int j = 0; j < num_read; ++j)
      bytes.push_back(buf[j]);
  }
  fclose(fp);
  send_bytes(bytes);
}

// Assumes data is not malformed!
void Server::send_hex_bytes(char **words) {
  vector<byte> bytes;
  for (int i = 0; words[i]; ++i)
    hex_word_to_bytes(words[i], bytes);
  send_bytes(bytes);
}

void Server::send_bytes(vector<byte> &bytes) {
  for (int i = 0; i < bytes.size(); ++i) {
    byte byte = bytes[i];
    int sysex_length;

    switch (byte & 0xf0) {
    case NOTE_OFF: case NOTE_ON: case POLY_PRESSURE: case CONTROLLER:
    case PROGRAM_CHANGE: case CHANNEL_PRESSURE: case PITCH_BEND:
    case SONG_POINTER:
      output->sendMessage(bytes.data() + i, 3);
      i += 2;
      break;
    case SONG_SELECT:
      output->sendMessage(bytes.data() + i, 2);
      ++i;
      break;
    case TUNE_REQUEST: case CLOCK: case START: case CONTINUE: case STOP:
    case SYSTEM_RESET:
      output->sendMessage(bytes.data() + i, 1);
      break;
    case SYSEX:
      sysex_length = 1;
      while (bytes[i] != EOX && i < bytes.size())
        ++sysex_length;
      output->sendMessage(bytes.data() + i, sysex_length);
      i += sysex_length;
      break;
    case ACTIVE_SENSE:
      break;
    default:
      cout << "??? status '" << setw(2) << hex << (int)byte << '\'' << endl;
      break;
    }
  }
}

void Server::send_file_or_bytes(char **words) {
  switch (words[0][0]) {
  case HEX_FILE_NAME_INDICATOR_CHAR:
    send_hex_file_bytes(&words[0][1]);
    break;
  case BIN_FILE_NAME_INDICATOR_CHAR:
    send_bin_file_bytes(&words[0][1]);
    break;
  default:
    send_hex_bytes(words);
    break;
  }
}

void Server::print_message(vector<byte> &msg) {
  int status = msg[0];
  int chan = (status & 0x0f) + 1;
  int high_nibble = status & 0xf0;
  int data1 = msg[1];
  int data2 = msg[2];

  switch (high_nibble) {
  case NOTE_OFF:
    print_note(msg, "off");
    break;
  case NOTE_ON:
    print_note(msg, data2 == 0 ? "off" : "on");
    break;
  case POLY_PRESSURE:
    print_three_byte_chan(msg, "ppress");
    break;
  case CONTROLLER:
    print_three_byte_chan(msg, "cntrl");
    break;
  case PROGRAM_CHANGE:
    print_two_byte(msg, "pchg");
    break;
  case CHANNEL_PRESSURE:
    print_two_byte(msg, "cpress");
    break;
  case PITCH_BEND:
    print_three_byte_chan(msg, "pbend");
    break;
  case 0xf0:
    print_sys_common(msg);
    break;
  default:
    if (sysex_state == SYSEX_PROCESSING)
      print_four_sysex_bytes(msg);
    else {
      cout << "??? status" << endl;
      print_four_sysex_bytes(msg);
    }
    break;
  }
}

void note_num_to_name(int num, char *buf) {
  int oct = (num / 12) - 1;
  const char *note = NOTE_NAMES[num % 12];
  snprintf(buf, 4, "%s%d", note, oct);
}

void Server::print_note(vector<byte> &msg, const char * const name) {
  char buf[8];
  int status = msg[0];
  int chan = (status & 0x0f) + 1;
  int note = msg[1];
  int velocity = msg[2];

  note_num_to_name(note, buf);
  cout << name << "\tch " << chan << '\t' << buf << '\t' << velocity << endl;
}

void Server::print_three_byte_chan(vector<byte> &msg, const char * const name) {
  int status = msg[0];
  int chan = (status & 0x0f) + 1;
  cout << name << "\tch " << chan
       << '\t' << msg[1]
       << '\t' << msg[2]
       << endl;
}

void Server::print_two_byte(vector<byte> &msg, const char * const name) {
  int status = msg[0];
  int chan = (status & 0x0f) + 1;
  cout << name << "\tch " << chan
       << '\t' << msg[1]
       << endl;
}

void Server::print_four_sysex_bytes(vector<byte> &msg) {
  // to hell with cout << setfill << setw << right << hex
  printf("  %02x %02x %02x %02x\n", msg[0], msg[1], msg[2], msg[3]);
  for (int i = 0; i < 4; ++i) {
    if ((msg[i] & 0x80) != 0)
      sysex_state = SYSEX_DONE;
  }
}

void Server::print_sys_common(vector<byte> &msg) {
  switch (msg[0]) {
  case SYSEX:
    cout << "sysex" << endl;
    print_four_sysex_bytes(msg);
    sysex_state = SYSEX_PROCESSING;
    break;
  case SONG_POINTER:
    cout << "songptr\t" << msg[1] << '\t' << msg[2] << endl;
    break;
  case SONG_SELECT:
    cout << "songsel\t" << msg[1] << endl;
    break;
  case TUNE_REQUEST:
    cout << "tunereq" << endl;
    break;
  case EOX:
    cout << "eox" << endl;
    sysex_state = SYSEX_PROCESSING;
    break;
  case CLOCK:
    cout << "clock" << endl;
    break;
  case START:
    cout << "start" << endl;
    break;
  case CONTINUE:
    cout << "cont" << endl;
    break;
  case STOP:
    cout << "stop" << endl;
    break;
  case ACTIVE_SENSE:
    cout << "asense" << endl;
    break;
  case SYSTEM_RESET:
    cout << "reset" << endl;
    break;
  default:
    cout << "???" << endl;
    break;
  }
}

void Server::print_sysex_bytes() {
  for (size_t offset = 0; offset < bytes.size(); offset += 16)
    print_sysex_line(offset);
}

void Server::print_sysex_line(size_t offset) {
  size_t len = (offset + 16 < bytes.size()) ? 16 : bytes.size() - offset + 1;

  printf("%08lx:", offset);
  for (size_t i = 0; i < len; ++i) {
    byte b = bytes[i];
    printf("%s %02x", i == 8 ? "  " : "", b);
  }
  printf("  ");
  for (size_t i = 0; i < len; ++i) {
    byte b = bytes[i];
    printf("%s%c", i == 8 ? "  " : "", (b >= 32 && b <= 127) ? b : '.');
  }
  printf("\n");
}

// Returns when we see a message.
void Server::wait_for_message() {
  struct timespec rqtp = {0, SLEEP_NANOSECS};
  time_t start_time = time(nullptr);

  bytes.clear();
  monitoring = 1;
  while (bytes.size() == 0) {
    input->getMessage(&bytes);
    if (bytes.size() > 0)
      return;
    if (nanosleep(&rqtp, nullptr) == -1)
      return;                   // TODO handle error
  }
}
