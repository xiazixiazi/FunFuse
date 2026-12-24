from  bin2asm_wr import bin2asm_
from asm2vec_wr import asm2vec_
import argparse
import os,shutil
from pathlib import Path
import pickle
import tqdm

TEMP_PATH=r"./temp_dir/"
RESPATH="./output/"
def clean_folder(bin_folder)->int:
    bin_folder=Path(bin_folder)
    if os.path.exists(bin_folder):
        for file_path in os.listdir(bin_folder):
            try:
               if os.path.isfile(bin_folder/file_path):
                    os.remove(bin_folder/file_path)
               elif os.path.isdir(bin_folder/file_path):
                   shutil.rmtree(bin_folder/file_path)
            except Exception as error:
                print(error)
                return 1
        pass
    else:
        try:
            os.mkdir(bin_folder)
        except OSError as error:
            print(error)
            return 1
    return 0

if __name__=="__main__":
    parse=argparse.ArgumentParser(description="asm2vec model arguments")
    parse.add_argument("--bin",dest="bin",type=str,required=True,help="the first binary")

    #parse.add_argument("--output_dir",dest="output_dir",default="./output",help="the temp data to store")
    args=parse.parse_args()
    bin_path=args.bin

    clean_folder(TEMP_PATH)
    bin2asm_(bin_path)

    func_embed_dict={}
    for func in tqdm.tqdm(sorted(os.listdir(Path(TEMP_PATH)))):
        func_asm_path=Path(TEMP_PATH)/Path(func)
        func_addr,func_embed=asm2vec_(func_asm_path)
        func_embed_dict[func_addr]=func_embed
    
    # save the result
    bin_name=Path(bin_path).name+".pkl"
    with open(Path(RESPATH)/bin_name,"wb")as f:
        pickle.dump(func_embed_dict,f)
    pass