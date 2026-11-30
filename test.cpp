#include <iostream>
#include <string>
#include <vector>
#include <mutex>
#include <condition_variable>
#include <atomic>
#include <cstdint>
#include <thread>
#include <chrono>

using namespace std;

std::vector<std::thread> hebrasCreadas;
thread_local int id_hebra = 0;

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

struct Registro {
  long version = 0;
  long double_version = 0;
};

struct ContadoresAtomicos{
  uint64_t fallos_ocupado=0;
  uint64_t fallos_esc_esperando=0;
  uint64_t fallos_cas=0;
};

thread_local ContadoresAtomicos contadores_hebra;

enum class Politica { Lectores, Escritores, Fifo };

void imprimirAnotacion(AnotacionTraza anotacion) {
  cout << "[" << anotacion.hebra <<  "] ";
  if(anotacion.tipo == Tipo::Lectora) cout << "Lectora: ";
  else cout << "Escritora: ";
  if (anotacion.accion == Accion::Pide) cout << "pide \n";
  else if(anotacion.accion == Accion::Entra) cout << "entra\n";
  else cout << "sale\n";
}

class MonitorRW : public ControlRW {
public:
    explicit MonitorRW(Politica p) {
      this->politica = p;
    };
    //TODO : Implementar .turno para cuando se implemente FIFO.
    // Implementar modo FIFO
    void entrar_lectura() override {
      std::unique_lock<std::mutex> lk(m);

      AnotacionTraza t_Pide;
      t_Pide.hebra = id_hebra; t_Pide.tipo = Tipo::Lectora; t_Pide.accion = Accion::Pide; t_Pide.turno = -1;
      traza.push_back(t_Pide);
      imprimirAnotacion(t_Pide);

      ++lectoresEsperando;
      cvLectores.wait(lk, [&] {
        //Lectores: Se espera a que no haya escritores activos
        if(politica == Politica::Lectores) {
          return !escribiendo;
        }
        //Escritores: Se espera a que nadie este escribiendo, y además que no haya escritores esperando
        else /* if (politica == Politica::Escritores) */ return !escribiendo && escritoresEsperando == 0;
      });
      --lectoresEsperando;
      ++lectores;
      
      AnotacionTraza t_Entra;
      t_Entra.hebra = id_hebra; t_Entra.tipo = Tipo::Lectora; t_Entra.accion = Accion::Entra; t_Entra.turno = -1;
      traza.push_back(t_Entra);
      imprimirAnotacion(t_Entra);
    }
    void salir_lectura() override {
      std::lock_guard<std::mutex> lk(m);
      if (--lectores == 0)
          cvEscritores.notify_one();
      
      AnotacionTraza t_Sale;
      t_Sale.hebra = id_hebra; t_Sale.tipo = Tipo::Lectora; t_Sale.accion = Accion::Sale; t_Sale.turno = -1;
      traza.push_back(t_Sale);
      imprimirAnotacion(t_Sale);
    }
    void entrar_escritura() override {
      std::unique_lock<std::mutex> lk(m);

      AnotacionTraza t_Pide;
      t_Pide.hebra = id_hebra; t_Pide.tipo = Tipo::Escritora; t_Pide.accion = Accion::Pide; t_Pide.turno = -1;
      traza.push_back(t_Pide);
      imprimirAnotacion(t_Pide);

      ++escritoresEsperando;
      cvEscritores.wait(lk, [&] {
        //Se espera a que nadie este escribiendo y nadie este leyendo
        return !escribiendo && lectores == 0;
      });
      --escritoresEsperando;
      escribiendo = true;

      AnotacionTraza t_Entra;
      t_Entra.hebra = id_hebra; t_Entra.tipo = Tipo::Escritora; t_Entra.accion = Accion::Entra; t_Entra.turno = -1;
      traza.push_back(t_Entra);
      imprimirAnotacion(t_Entra);
    }
    void salir_escritura() override {
      std::lock_guard<std::mutex> lk(m);
      escribiendo = false;
      // Lectores: Al terminar un escritor, todos los lectores esperando tienen el paso para escribir, si no hay ningún lector esperando pasa a escribir el siguiente
      if(politica == Politica::Lectores) {
        if (lectoresEsperando > 0)
          cvLectores.notify_all();
        else
          cvEscritores.notify_one();
      }
      // Escritores: Si hay escritores esperando, se le cede el paso a uno de ellos. De lo contrario se le avisa a todos los lectores
      else /* if (politica == Politica::Escritores) */ {
        if (escritoresEsperando > 0)
            cvEscritores.notify_one();
        else
            cvLectores.notify_all();
      }

      AnotacionTraza t_Sale;
      t_Sale.hebra = id_hebra; t_Sale.tipo = Tipo::Escritora; t_Sale.accion = Accion::Sale; t_Sale.turno = -1;
      traza.push_back(t_Sale);
      imprimirAnotacion(t_Sale);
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
  int lectoresEsperando = 0;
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
        if (esc_act != 0ULL) {
          contadores_hebra.fallos_ocupado++;
          std::this_thread::yield();
          esperado = estado.load();
          continue;
        }

      if(esc_esp != 0ULL){
        contadores_hebra.fallos_esc_esperando++;
        std::this_thread::yield();
        esperado=estado.load();
      }
        std::uint64_t nuevo = esperado + 1ULL;
        if (estado.compare_exchange_weak(esperado, nuevo)) {
          return;
        }
        contadores_hebra.fallos_cas++;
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
          contadores_hebra.fallos_ocupado++;
          std::this_thread::yield();
          esperado = estado.load();
          continue;
        }
        std::uint64_t nuevo = (esperado - (1ULL << SHIFT_ESC_ESP)) | (1ULL << SHIFT_ESC_ACT);
        if (estado.compare_exchange_weak(esperado, nuevo)) {
          return;
        }
        contadores_hebra.fallos_cas++;
      }
    }

    void salir_escritura() override {
      estado.fetch_sub(1ULL << SHIFT_ESC_ACT);
    }

    void acumular_estadistica_hebras(){
      std::lock_guard<std::mutex> lk(mtx_stats);
      totales.fallos_ocupado += contadores_hebra.fallos_ocupado;
      totales.fallos_esc_esperando += contadores_hebra.fallos_esc_esperando;
      totales.fallos_cas += contadores_hebra.fallos_cas;
      contadores_hebra = ContadoresAtomicos{};
    }

    ContadoresAtomicos obtener_estadisticas(){
      return totales;
    }

  private:
    static constexpr std::uint64_t MASK_16       = 0xFFFFULL;
    static constexpr unsigned int  SHIFT_ESC_ACT = 16;
    static constexpr unsigned int  SHIFT_ESC_ESP = 17;

    std::atomic<std::uint64_t> estado;
    std::mutex mtx_stats;
    ContadoresAtomicos totales;
};

// Cada rama de lectura espera a que el monitor le de su turno, luego, lee cuantas veces diga K antes de ceder su turno
void simularLectura(MonitorRW* rw, int K, int dur, Registro* reg, int id) {
  id_hebra = id;
  rw->entrar_lectura();
  for(int i = 0; i < K; i++) {
    if(reg->double_version != 2 * reg->version) cout << "Error de lectura!\n";
  }
  rw->salir_lectura();
  std::this_thread::sleep_for(std::chrono::microseconds(dur));
}

// Cada rama de escritura espera a que el monitor le de su turno, luego, escribe cuantas veces diga K antes de ceder su turno
void simularEscritura(MonitorRW* rw, int K, int dur, Registro* reg, int id) {
  id_hebra = id;
  rw->entrar_escritura();
  for(int i = 0; i < K; i++) {
    reg->version++;
    reg->double_version = 2 * reg->version;
  }
  rw->salir_escritura();
  std::this_thread::sleep_for(std::chrono::microseconds(dur));
}

// Se crean L operaciones de lectura y E operaciones de escritura, que durarán lo que habrá ingresado el usuario
void simularOperaciones(MonitorRW* rw, int L, int E, int K, int dur_lec, int dur_esc, Registro* reg) {
  for(int i = 0; i < L;i++) {
    hebrasCreadas.push_back(thread(simularLectura, rw, K, dur_lec, reg, i));
  }
  for(int i = 0; i < E;i++) {
    hebrasCreadas.push_back(thread(simularEscritura, rw, K, dur_esc, reg, i+L));
  }
}

void correrLecturaAtomica(ControlAtomicoRW* rw, int K, int dur, Registro* reg, int id){
  id_hebra = id;
  for(int i=0; i<K; i++){
    rw->entrar_lectura();
    if(reg->double_version != 2 * reg->version) cout << "Error de lectura!\n";
    if(dur > 0) std::this_thread::sleep_for(std::chrono::microseconds(dur));
    rw->salir_lectura();
  }
  rw->acumular_estadistica_hebras();
};

void correrEscrituraAtomica(ControlAtomicoRW* rw, int K, int dur, Registro* reg, int id){
  id_hebra = id;
  for(int i=0; i<K; i++){
    rw->entrar_escritura();
    reg->version++;
    reg->double_version = 2 * reg->version;
    if(dur > 0) std::this_thread::sleep_for(std::chrono::microseconds(dur));
    rw->salir_escritura();
  }
  rw->acumular_estadistica_hebras();
};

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
    } if(argDurLec < 0 || argDurEsc < 0) {
      cout << "Las duraciones deben ser de al menos 0\n";
      return 1;
    }

    //Para el modo que usa el Monitor
    if(argModo.compare("cond") == 0) {
      // Se decide y almacena la politica que eligió el usuario para crear un monitor que la siga
      Politica polFinal;
      if(argPolitica.compare("lectores") == 0) {
        polFinal = Politica::Lectores;
      } else if(argPolitica.compare("escritores") == 0) {
        polFinal = Politica::Escritores;
      } else if (argPolitica.compare("fifo") == 0) {
        polFinal = Politica::Fifo;
      } else {cout << "Politicas: <lectores>, <escritores>, <fifo>"; return 1;}

      // Se crea el monitor y se llama a simular todas las operaciones con los parámetros del usuario
      MonitorRW rw = MonitorRW(polFinal);
      Registro reg;
      reg.version = 0; reg.double_version = 0;
      simularOperaciones(&rw, argLectores, argEscritores, argOpPorHebra, argDurLec, argDurEsc, &reg);

      // Las hebras son almacenadas en un vector para poder crear una cantidad arbitraria y poder cerrarlas correctamente
      for(auto& thread : hebrasCreadas) {
        if(thread.joinable()) thread.join();
      }

      // TODO : Implementar verificar_traza(), eliminar impresión en pantalla
      // Se imprime la traza y el registro en pantalla como debugging para ver que funciona correctamente

      cout << "Version: " << reg.version << " Doble: " << reg.double_version << "\n";
    }
    else if (argModo.compare("atomic") == 0) {
      if(argPolitica.compare("escritores")!=0){
        cout << "Modo atomic solo soporta politica de escritores\n";
        return 1;
      }
      ControlAtomicoRW rw;
      Registro reg;
      reg.version = 0;
      reg.double_version = 0;

      for(int i=0; i<argLectores; i++){
        hebrasCreadas.push_back(thread(correrLecturaAtomica, &rw, argOpPorHebra, argDurLec, &reg, i));
      }
      for(int i=0; i<argEscritores; i++){
        hebrasCreadas.push_back(thread(correrEscrituraAtomica, &rw, argOpPorHebra, argDurEsc, &reg, i+argLectores));
      }
      for(auto& thread : hebrasCreadas) {
        if(thread.joinable()) thread.join();
      }

      ContadoresAtomicos totales = rw.obtener_estadisticas();
      cout << "Modo: atomic\n";
    }
    else {cout << "Modos: <cond>, <atomic>";}
  }
  else {cout << "./rw <modo> <politica> <L> <E> <K> <dur_lec_us> <dur_esc_us> [notraza]\n";}
  
  return 0;
}