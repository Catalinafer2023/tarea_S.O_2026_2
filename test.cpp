#include <iostream>
#include <string>
#include <vector>
#include <mutex>
#include <condition_variable>
#include <atomic>
#include <cstdint>
#include <thread>

using namespace std;


class ControlRW {
public:
    virtual ~ControlRW() = default;
    virtual void entrar_lectura() = 0;
    virtual void salir_lectura() = 0;
    virtual void entrar_escritura() = 0;
    virtual void salir_escritura() = 0;
};

enum class Tipo { Lectora, Escritora };
enum class Accion { Pide, Entra, Sale };

struct AnotacionTraza {
  int hebra;
  Tipo tipo;
  Accion accion;
  long turno;
};

enum class Politica { Lectores, Escritores, Fifo };

class MonitorRW : public ControlRW {
public:
    explicit MonitorRW(Politica p) {
      this->politica = p;
    };
    void entrar_lectura() override {
      std::unique_lock<std::mutex> lk(m);

      //TODO : Implementar .turno para cuando se implemente FIFO. Implementar .hebra una vez se trabaje mejor main
      AnotacionTraza t_Pide;
      t_Pide.hebra = 1; t_Pide.tipo = Tipo::Lectora; t_Pide.accion = Accion::Pide; t_Pide.turno = -1;
      traza.push_back(t_Pide);

      cvLectores.wait(lk, [&] {
        if(politica == Politica::Lectores) return !escribiendo;
        else if(politica == Politica::Escritores) return !escribiendo && escritoresEsperando == 0 && trazaEsperando == 0;
      });
      ++lectores;

      AnotacionTraza t_Entra;
      t_Entra.hebra = 1; t_Entra.tipo = Tipo::Lectora; t_Entra.accion = Accion::Entra; t_Entra.turno = -1;
      traza.push_back(t_Entra);
    }
    void salir_lectura() override {
      std::lock_guard<std::mutex> lk(m);
      if(--lectores == 0) {
        //TODO : Implementar .turno para cuando se implemente FIFO. Implementar .hebra una vez se trabaje mejor main
        AnotacionTraza t_Sale;
        t_Sale.hebra = 1; t_Sale.tipo = Tipo::Lectora; t_Sale.accion = Accion::Sale; t_Sale.turno = -1;
        traza.push_back(t_Sale);

        cvEscritores.notify_one();
      }
    }
    void entrar_escritura() override {
      std::unique_lock<std::mutex> lk(m);

      //TODO : Implementar .turno para cuando se implemente FIFO. Implementar .hebra una vez se trabaje mejor main
      AnotacionTraza t_Pide;
      t_Pide.hebra = 1; t_Pide.tipo = Tipo::Escritora; t_Pide.accion = Accion::Pide; t_Pide.turno = -1;
      traza.push_back(t_Pide);

      ++escritoresEsperando;
      cvEscritores.wait(lk, [&] {
        return !escribiendo && lectores == 0 && trazaEsperando == 0;
      });
      --escritoresEsperando;
      escribiendo = true;

      AnotacionTraza t_Entra;
      t_Entra.hebra = 1; t_Entra.tipo = Tipo::Escritora; t_Entra.accion = Accion::Entra; t_Entra.turno = -1;
      traza.push_back(t_Entra);
    }
    void salir_escritura() override {
      std::lock_guard<std::mutex> lk(m);
      escribiendo = false;
      if(politica == Politica::Lectores) {
        //TODO : Implementar .turno para cuando se implemente FIFO. Implementar .hebra una vez se trabaje mejor main
        AnotacionTraza t_Sale;
        t_Sale.hebra = 1; t_Sale.tipo = Tipo::Escritora; t_Sale.accion = Accion::Sale; t_Sale.turno = -1;
        traza.push_back(t_Sale);

        cvLectores.notify_all();
      }
      else if(politica == Politica::Escritores){
        //TODO : Implementar .turno para cuando se implemente FIFO. Implementar .hebra una vez se trabaje mejor main
        AnotacionTraza t_Sale;
        t_Sale.hebra = 1; t_Sale.tipo = Tipo::Escritora; t_Sale.accion = Accion::Sale; t_Sale.turno = -1;
        traza.push_back(t_Sale);

        if(escritoresEsperando > 0)
          cvEscritores.notify_one();
        else
          cvLectores.notify_all();
      }
    }
    std::vector<AnotacionTraza> obtener_traza() {
      std::unique_lock<std::mutex> lk(m);
      ++trazaEsperando;
      cvTraza.wait(lk, [&] {
        return !escribiendo && lectores == 0;
      });
      --trazaEsperando;
      return traza;
    }
private:
    Politica politica;
    std::mutex m;
    std::vector<AnotacionTraza> traza;

    std::condition_variable cvLectores, cvEscritores, cvTraza;
    int lectores = 0;
    int escritoresEsperando = 0;
    bool escribiendo = false;
    int trazaEsperando = 0;
};


class ControlAtomicoRW : public ControlRW {
  public:
    static_assert(std::atomic<std::uint64_t>::is_always_lock_free);

    ControlAtomicoRW() : estado(0) {}

    void entrar_lectura() override {
      std::uint64_t esperado = estado.load();
      while (true) {
        std::uint64_t esc_act = (esperado >> SHIFT_ESC_ACT) & 1ULL;
        std::uint64_t esc_esp = (esperado >> SHIFT_ESC_ESP) & MASK_16;
        if (esc_act != 0ULL || esc_esp != 0ULL) {
          std::this_thread::yield();
          esperado = estado.load();
          continue;
        }
        std::uint64_t nuevo = esperado + 1ULL;
        if (estado.compare_exchange_weak(esperado, nuevo)) {
          return;
        }
      }
    }

    void salir_lectura() override {
      estado.fetch_sub(1ULL);
    }

    void entrar_escritura() override {
      estado.fetch_add(1ULL << SHIFT_ESC_ESP);
      std::uint64_t esperado = estado.load();
      while (true) {
        std::uint64_t lec_act = esperado & MASK_16;
        std::uint64_t esc_act = (esperado >> SHIFT_ESC_ACT) & 1ULL;
        if (lec_act != 0ULL || esc_act != 0ULL) {
          std::this_thread::yield();
          esperado = estado.load();
          continue;
        }
        std::uint64_t nuevo = (esperado - (1ULL << SHIFT_ESC_ESP)) | (1ULL << SHIFT_ESC_ACT);
        if (estado.compare_exchange_weak(esperado, nuevo)) {
          return;
        }
      }
    }

    void salir_escritura() override {
      estado.fetch_sub(1ULL << SHIFT_ESC_ACT);
    }

  private:
    static constexpr std::uint64_t MASK_16       = 0xFFFFULL;
    static constexpr unsigned int  SHIFT_ESC_ACT = 16;
    static constexpr unsigned int  SHIFT_ESC_ESP = 17;

    std::atomic<std::uint64_t> estado;
};

void simularOperaciones(Politica p, int L, int E, int K, int dur_lec, int dur_esc) {
  
}

int main(int argc, char *argv[]) {
  /*

  INPUT USUARIO
  ./rw <modo> <politica> <L> <E> <K> <dur_lec_us> <dur_esc_us> [notraza]

  modo : cond/atomic
  politica : lectores/escritores/fifo
  L : Numero de Lectores : L >= 1
  E : Numero de Escritores : E >= 1
  L + E <= 1000

  K : Operaciones por Hebra >= 1

  */
  if(argc >= 8) {
    string argModo = argv[1];
    string argPolitica = argv[2];
    int argLectores = stoi(argv[3]);
    int argEscritores = stoi(argv[4]);
    int argOpPorHebra = stoi(argv[5]);
    int argDurLec = stoi(argv[6]);
    int argDurEsc = stoi(argv[7]);

    if(argLectores < 1 || argEscritores < 1) {
      cout << "La cantidad de lectores y escritores debe ser al menos 1\n";
      return 1;
    } if(argLectores + argEscritores > 1000) {
      cout << "No puede haber más de 1000 escritores y lectores en total\n";
      return 1;
    } if(argOpPorHebra < 1) {
      cout << "Debe haber al menos una operación por hebra\n";
      return 1;
    }

    if(argModo.compare("cond") == 0) {
      if(argPolitica.compare("lectores") == 0) {
        simularOperaciones(Politica::Lectores, argLectores, argEscritores, argOpPorHebra, argDurLec, argDurEsc);
      } else if(argPolitica.compare("escritores") == 0) {
        simularOperaciones(Politica::Escritores, argLectores, argEscritores, argOpPorHebra, argDurLec, argDurEsc);
      } else if (argPolitica.compare("fifo") == 0) {
        simularOperaciones(Politica::Fifo, argLectores, argEscritores, argOpPorHebra, argDurLec, argDurEsc);
        
      } else {cout << "Politicas: <lectores>, <escritores>, <fifo>";}
    }
    else if (argModo.compare("atomic") == 0) {
      cout << "Modo: atomic\n";
    }
    else {cout << "Modos: <cond>, <atomic>";}
  }
  else {cout << "./rw <modo> <politica> <L> <E> <K> <dur_lec_us> <dur_esc_us> [notraza]\n";}
  
  return 0;
}