#include <iostream>
#include <filesystem>
#include <fstream>
#include <vector>
#include <string>
#include <chrono>
#include <sstream>
#include <iomanip>
#include <cstring>
#include <algorithm>
#include <ctime>
#include <map>

#ifdef _WIN32
    #include <windows.h>
    #define ZIP_CMD "powershell Compress-Archive -Force"
#else
    #include <unistd.h>
    #include <sys/stat.h>
    #define ZIP_CMD "zip -r -q"
#endif

namespace fs = std::filesystem;

class BackupManager {
private:
    std::string sourcePath;
    std::string destPath;
    std::string historyFile;
    bool useCompression;
    
    struct FileInfo {
        std::string path;
        std::time_t lastModified;
        uintmax_t size;
        
        bool operator==(const FileInfo& other) const {
            return path == other.path && lastModified == other.lastModified && size == other.size;
        }
    };
    
    // Conversão segura de file_time_type para time_t
    std::time_t to_time_t(const fs::file_time_type& ftime) {
        // Converter para system_clock::time_point
        auto sctp = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
            ftime - fs::file_time_type::clock::now() + std::chrono::system_clock::now()
        );
        
        // Converter para time_t
        return std::chrono::system_clock::to_time_t(sctp);
    }
    
    std::vector<FileInfo> loadHistory() {
        std::vector<FileInfo> history;
        std::ifstream file(historyFile);
        
        if (!file.is_open()) {
            return history;
        }
        
        std::string line;
        while (std::getline(file, line)) {
            std::istringstream iss(line);
            FileInfo info;
            std::getline(iss, info.path, '|');
            iss >> info.lastModified;
            iss.ignore();
            iss >> info.size;
            history.push_back(info);
        }
        
        return history;
    }
    
    void saveHistory(const std::vector<FileInfo>& history) {
        std::ofstream file(historyFile);
        
        for (const auto& info : history) {
            file << info.path << "|" << info.lastModified << "|" << info.size << "\n";
        }
    }
    
    FileInfo getFileInfo(const fs::path& filePath) {
        FileInfo info;
        info.path = filePath.string();
        
        try {
            if (fs::exists(filePath) && fs::is_regular_file(filePath)) {
                auto ftime = fs::last_write_time(filePath);
                info.lastModified = to_time_t(ftime);
                info.size = fs::file_size(filePath);
            } else {
                info.lastModified = 0;
                info.size = 0;
            }
        } catch (const std::exception& e) {
            std::cerr << "Erro ao obter info de " << filePath << ": " << e.what() << std::endl;
            info.lastModified = 0;
            info.size = 0;
        }
        
        return info;
    }
    
    bool isFileModified(const FileInfo& current, const std::vector<FileInfo>& history) {
        for (const auto& oldInfo : history) {
            if (oldInfo.path == current.path) {
                return oldInfo.lastModified != current.lastModified || oldInfo.size != current.size;
            }
        }
        return true; // Arquivo novo
    }
    
    void copyFile(const fs::path& src, const fs::path& dst) {
        try {
            fs::create_directories(dst.parent_path());
            fs::copy(src, dst, fs::copy_options::overwrite_existing);
            std::cout << "  Copiado: " << src.filename() << " (" 
                      << fs::file_size(src) << " bytes)" << std::endl;
        } catch (const std::exception& e) {
            std::cerr << "  Erro ao copiar " << src << ": " << e.what() << std::endl;
        }
    }
    
    std::string getTimestamp() {
        auto now = std::chrono::system_clock::now();
        auto time = std::chrono::system_clock::to_time_t(now);
        std::tm tm;
        
        #ifdef _WIN32
            localtime_s(&tm, &time);
        #else
            localtime_r(&time, &tm);
        #endif
        
        std::ostringstream oss;
        oss << std::put_time(&tm, "%Y%m%d_%H%M%S");
        return oss.str();
    }
    
    // Versão alternativa usando stat para sistemas Unix
    #ifndef _WIN32
    std::time_t getFileModificationTime(const fs::path& filePath) {
        struct stat fileStat;
        if (stat(filePath.c_str(), &fileStat) == 0) {
            return fileStat.st_mtime;
        }
        return 0;
    }
    #endif
    
public:
    BackupManager(const std::string& src, const std::string& dst, bool compress = true)
        : sourcePath(src), destPath(dst), useCompression(compress) {
        
        // Criar diretório de destino se não existir
        fs::create_directories(dst);
        
        // Arquivo de histórico
        historyFile = destPath + "/backup_history.txt";
    }
    
    void performIncrementalBackup() {
        std::cout << "Iniciando backup incremental..." << std::endl;
        std::cout << "Origem: " << sourcePath << std::endl;
        std::cout << "Destino: " << destPath << std::endl;
        
        // Carregar histórico anterior
        auto oldHistory = loadHistory();
        std::vector<FileInfo> newHistory;
        std::vector<fs::path> modifiedFiles;
        std::vector<fs::path> newFiles;
        
        // Coletar informações dos arquivos atuais
        std::cout << "\nAnalisando arquivos..." << std::endl;
        
        try {
            for (const auto& entry : fs::recursive_directory_iterator(sourcePath)) {
                if (entry.is_regular_file()) {
                    FileInfo currentInfo = getFileInfo(entry.path());
                    
                    if (currentInfo.lastModified == 0) {
                        continue; // Ignorar arquivos com erro
                    }
                    
                    // Verificar se o arquivo foi modificado
                    bool modified = true;
                    for (const auto& oldInfo : oldHistory) {
                        if (oldInfo.path == currentInfo.path) {
                            modified = (oldInfo.lastModified != currentInfo.lastModified || 
                                       oldInfo.size != currentInfo.size);
                            if (modified) {
                                std::cout << "  Modificado: " << entry.path().filename() 
                                          << " (" << currentInfo.size << " bytes)" << std::endl;
                            }
                            break;
                        }
                    }
                    
                    if (modified) {
                        modifiedFiles.push_back(entry.path());
                        if (std::find_if(oldHistory.begin(), oldHistory.end(),
                            [&](const FileInfo& info) { return info.path == currentInfo.path; }) 
                            == oldHistory.end()) {
                            newFiles.push_back(entry.path());
                        }
                    }
                    
                    newHistory.push_back(currentInfo);
                }
            }
        } catch (const std::exception& e) {
            std::cerr << "Erro ao analisar diretório: " << e.what() << std::endl;
            return;
        }
        
        std::cout << "\nResumo da análise:" << std::endl;
        std::cout << "  Total de arquivos: " << newHistory.size() << std::endl;
        std::cout << "  Arquivos modificados: " << modifiedFiles.size() << std::endl;
        std::cout << "  Novos arquivos: " << newFiles.size() << std::endl;
        
        if (modifiedFiles.empty()) {
            std::cout << "\nNenhum arquivo modificado encontrado." << std::endl;
            saveHistory(newHistory);
            return;
        }
        
        // Criar diretório para backup incremental
        std::string timestamp = getTimestamp();
        std::string incrementalDir = destPath + "/incremental_" + timestamp;
        fs::create_directories(incrementalDir);
        
        std::cout << "\nCopiando arquivos modificados..." << std::endl;
        
        // Copiar arquivos modificados
        int copiedCount = 0;
        for (const auto& file : modifiedFiles) {
            try {
                // Manter estrutura de diretórios relativa
                fs::path relativePath = fs::relative(file, sourcePath);
                fs::path destFile = incrementalDir + "/" + relativePath.string();
                
                copyFile(file, destFile);
                copiedCount++;
            } catch (const std::exception& e) {
                std::cerr << "Erro ao processar " << file << ": " << e.what() << std::endl;
            }
        }
        
        // Compactar se solicitado
        if (useCompression && copiedCount > 0) {
            std::cout << "\nCompactando backup..." << std::endl;
            std::string zipFile = destPath + "/backup_incremental_" + timestamp + ".zip";
            
            #ifdef _WIN32
                std::string cmd = ZIP_CMD + std::string(" \"") + incrementalDir + "\\*\" \"" + zipFile + "\"";
            #else
                std::string cmd = std::string(ZIP_CMD) + " \"" + zipFile + "\" \"" + incrementalDir + "\"/*";
            #endif
            
            std::cout << "  Executando: " << cmd << std::endl;
            int result = system(cmd.c_str());
            
            if (result == 0) {
                std::cout << "  Backup compactado: " << zipFile << std::endl;
                
                // Remover diretório não compactado
                try {
                    fs::remove_all(incrementalDir);
                    std::cout << "  Diretório temporário removido." << std::endl;
                } catch (const std::exception& e) {
                    std::cerr << "  Aviso: Não foi possível remover diretório temporário: " 
                              << e.what() << std::endl;
                }
            } else {
                std::cerr << "  Erro ao compactar backup. Código: " << result << std::endl;
            }
        } else if (copiedCount == 0) {
            std::cout << "\nNenhum arquivo foi copiado. Backup cancelado." << std::endl;
            try {
                fs::remove_all(incrementalDir);
            } catch (...) {
                // Ignorar erro
            }
            return;
        }
        
        // Salvar novo histórico
        saveHistory(newHistory);
        
        // Salvar log do backup
        std::string logFile = destPath + "/logs/backup_log_" + timestamp + ".txt";
        std::ofstream log(logFile);
        if (log.is_open()) {
            log << "Backup Incremental - " << timestamp << "\n";
            log << "Origem: " << sourcePath << "\n";
            log << "Destino: " << destPath << "\n";
            log << "Arquivos copiados: " << copiedCount << "\n";
            log << "Compactado: " << (useCompression ? "Sim" : "Não") << "\n";
            log << "\nArquivos modificados:\n";
            for (const auto& file : modifiedFiles) {
                log << "  " << file.string() << "\n";
            }
            log.close();
            std::cout << "  Log salvo: " << logFile << std::endl;
        }
        
        std::cout << "\n═══════════════════════════════════════════" << std::endl;
        std::cout << "Backup incremental concluído com sucesso!" << std::endl;
        std::cout << "Arquivos copiados: " << copiedCount << std::endl;
        std::cout << "═══════════════════════════════════════════" << std::endl;
    }
    
    void listHistory() {
        std::vector<FileInfo> history = loadHistory();
        
        if (history.empty()) {
            std::cout << "\nNenhum histórico de backup encontrado." << std::endl;
            return;
        }
        
        std::cout << "\nHistórico de backup (" << history.size() << " arquivos):\n";
        std::cout << "═══════════════════════════════════════════\n";
        
        // Agrupar por data para melhor visualização
        std::map<std::string, std::vector<FileInfo>> groupedByDate;
        
        for (const auto& info : history) {
            std::tm* tm = std::localtime(&info.lastModified);
            char dateStr[11];
            std::strftime(dateStr, sizeof(dateStr), "%Y-%m-%d", tm);
            groupedByDate[dateStr].push_back(info);
        }
        
        for (const auto& [date, files] : groupedByDate) {
            std::cout << "\nData: " << date << " (" << files.size() << " arquivos)\n";
            std::cout << "-------------------------------------------\n";
            
            for (const auto& info : files) {
                std::tm* tm = std::localtime(&info.lastModified);
                char timeStr[9];
                std::strftime(timeStr, sizeof(timeStr), "%H:%M:%S", tm);
                
                std::cout << "  " << fs::path(info.path).filename().string()
                          << " | Hora: " << timeStr
                          << " | Tamanho: " << formatFileSize(info.size)
                          << " | Caminho: " << info.path << "\n";
            }
        }
    }
    
    std::string formatFileSize(uintmax_t size) {
        const char* units[] = {"B", "KB", "MB", "GB", "TB"};
        int unitIndex = 0;
        double fileSize = static_cast<double>(size);
        
        while (fileSize >= 1024.0 && unitIndex < 4) {
            fileSize /= 1024.0;
            unitIndex++;
        }
        
        std::ostringstream oss;
        oss << std::fixed << std::setprecision(2) << fileSize << " " << units[unitIndex];
        return oss.str();
    }
};

void printHelp() {
    std::cout << "╔══════════════════════════════════════════╗" << std::endl;
    std::cout << "║            BACKUP INCREMENTAL            ║" << std::endl;
    std::cout << "╚══════════════════════════════════════════╝" << std::endl;
    std::cout << "\nUso:" << std::endl;
    std::cout << "  backup <origem> --dest <destino> [--zip] [--history]" << std::endl;
    std::cout << "\nParâmetros:" << std::endl;
    std::cout << "  <origem>        Diretório de origem para backup" << std::endl;
    std::cout << "  --dest          Diretório de destino do backup" << std::endl;
    std::cout << "  --zip           Compactar backup (opcional)" << std::endl;
    std::cout << "  --history       Listar histórico de backups" << std::endl;
    std::cout << "  --help          Mostrar esta ajuda" << std::endl;
    std::cout << "\nExemplos:" << std::endl;
    std::cout << "  backup ~/docs --dest /mnt/backup --zip" << std::endl;
    std::cout << "  backup C:\\Users\\Nome\\Documents --dest D:\\Backup" << std::endl;
    std::cout << "  backup . --dest ../backup_folder --history" << std::endl;
}

int main(int argc, char* argv[]) {
    if (argc < 2 || std::string(argv[1]) == "--help") {
        printHelp();
        return 0;
    }
    
    std::string sourcePath;
    std::string destPath;
    bool compress = false;
    bool showHistory = false;
    
    // Parse arguments
    for (int i = 1; i < argc; i++) {
        std::string arg = argv[i];
        
        if (arg == "--dest" && i + 1 < argc) {
            destPath = argv[++i];
        } else if (arg == "--zip") {
            compress = true;
        } else if (arg == "--history") {
            showHistory = true;
        } else if (arg == "backup" && i + 1 < argc) {
            sourcePath = argv[++i];
        } else if (i == 1) {
            sourcePath = arg;
        }
    }
    
    // Verificar se diretório de origem existe
    if (!fs::exists(sourcePath) || !fs::is_directory(sourcePath)) {
        std::cerr << "\n❌ ERRO: Diretório de origem não encontrado: " << sourcePath << std::endl;
        std::cerr << "Verifique o caminho e tente novamente.\n" << std::endl;
        return 1;
    }
    
    if (destPath.empty() && !showHistory) {
        std::cerr << "\n❌ ERRO: Diretório de destino não especificado." << std::endl;
        std::cerr << "Use --dest <caminho> para especificar o destino.\n" << std::endl;
        printHelp();
        return 1;
    }
    
    try {
        BackupManager backup(sourcePath, destPath, compress);
        
        if (showHistory) {
            backup.listHistory();
        } else {
            backup.performIncrementalBackup();
        }
    } catch (const std::exception& e) {
        std::cerr << "\n❌ ERRO durante o backup: " << e.what() << std::endl;
        return 1;
    }
    
    return 0;
}