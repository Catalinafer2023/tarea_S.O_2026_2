# tarea_S.O_2026_2
Comando compilación:
g++ -std=c++17 -O2 -pthread -o rw rw.cpp

Comandos ejecuión:
./rw cond escritores 6 2 100 200 500
./rw cond lectores 6 2 100 200 500
./rw cond fifo 6 2 100 200 500

./rw atomic escritores 6 2 100 200 500
./rw atomic escritores 2 6 100 500 200
