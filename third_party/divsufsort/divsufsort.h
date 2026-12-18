#pragma once

namespace libzpaq {
int divsufsort(const unsigned char* T, int* SA, int n);
int divbwt(const unsigned char* T, unsigned char* U, int* A, int n);
}
