# SAFE TEAM
# distributed under license: GPL 3 License http://www.gnu.org/licenses/

from asm_embedding.FunctionAnalyzerRadare import RadareFunctionAnalyzer
from argparse import ArgumentParser
from asm_embedding.FunctionNormalizer import FunctionNormalizer
from asm_embedding.InstructionsConverter import InstructionsConverter
from neural_network.SAFEEmbedder import SAFEEmbedder
from utils import utils
from pathlib import Path
from collections import defaultdict

temp_path_safe=Path(__file__).parent
TOKENIZOR_PATH=temp_path_safe/"data/i2v/word2id.json"
MODEL_PATH=temp_path_safe/"data/safe.pb"

class SAFE:

    def __init__(self, model):
        self.converter = InstructionsConverter(TOKENIZOR_PATH)
        self.normalizer = FunctionNormalizer(max_instruction=150)
        self.embedder = SAFEEmbedder(model)
        self.embedder.loadmodel()
        self.embedder.get_tensor()
        self.functions=dict()

    def embedd_function(self, filename, address):
        analyzer = RadareFunctionAnalyzer(filename, use_symbol=True, depth=0)
        # analyzer = RadareFunctionAnalyzer(filename, use_symbol=False, depth=0)
        functions_asm_list = analyzer.analyze()
        instructions_list = None
        embedding={}
        if functions_asm_list is None:
            print("Functions not found")
            return None
        for function_name in functions_asm_list:
            #if functions[function]['address'] == address:
            instructions_list = functions_asm_list[function_name]['filtered_instructions']
                #break
            converted_instructions = self.converter.convert_to_ids(instructions_list)
            instructions, length = self.normalizer.normalize_functions([converted_instructions])
            
            embedding[function_name] = self.embedder.embedd(instructions, length)[0].tolist()
            # embedding[functions_asm_list[function]["address"]] = self.embedder.embedd(instructions, length)
        return embedding
    # process the binary file
    def process_binary(self,filename:Path)->int:
        #analyzer = RadareFunctionAnalyzer(filename, use_symbol=False, depth=0)
        analyzer = RadareFunctionAnalyzer(filename, use_symbol=True, depth=0)
        self.functions = analyzer.analyze()
        return 1
    def filter_imp(self):
        func_names=list(self.functions.keys())
        
        for func_name in func_names:
            if "imp" in func_name.__str__().split("."):
                del self.functions[func_name]
        return
    
    def normal_instrucion(self)->dict:
        
        instructions_list = None
        if self.functions.__len__() == 0:
            print("Functions not found")
            return 0
        else:
            for function in self.functions:

                #if functions[function]['address'] == address:
                instructions_list = self.functions[function]['filtered_instructions']
                    #break
                converted_instructions = self.converter.convert_to_ids(instructions_list)
                instructions, length = self.normalizer.normalize_functions([converted_instructions])
               
                self.functions[function]["filtered_instructions"]=instructions
                self.functions[function]['length']=length
            return 1
    
    def std_model(self,asm_segment:list,length:int)->any:
       return self.embedder.embedd(asm_segment,lengths_input=length)


def safe_get_embed(obj_file):
    safe = SAFE(MODEL_PATH)
    embedding = safe.embedd_function(obj_file,address=0)
    return embedding

def main():
    # utils.print_safe()
    parser = ArgumentParser(description="Safe Embedder")
    parser.add_argument("-m", "--model",  default="/home/test/my_lib/key_bb_adversary_dataset/SAFE/data/safe.pb", help="Safe trained model to generate function embeddings")
    parser.add_argument("-i", "--input",  default="/home/test/my_lib/key_bb_adversary/CriticalBlockPass_llvm_12_module_analysis/coreutils_analysis/original_objs/cat_orig.o", help="Input executable that contains the function to embedd")
    parser.add_argument("-a", "--address",default="0", help="Hexadecimal address of the function to embedd")

    args = parser.parse_args()

    # address = int(args.address, 16)
    safe_get_embed(args.input)

if __name__ == '__main__':
    main()


