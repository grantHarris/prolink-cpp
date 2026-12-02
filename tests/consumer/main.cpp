#include "prolink/prolink.h"

int main() {
  const prolink::Config config;
  return config.Validate() ? 0 : 1;
}
